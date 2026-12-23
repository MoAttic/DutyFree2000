// SPDX-License-Identifier: GPL-3.0-or-later
#include "options_store.h"
#include "qcommon/com_pack.h"
#include <limits>
#include <nlohmann/json.hpp>

using nlohmann::json;

/** The settings.json keys of the three list settings that are not table fields. */
static constexpr const char *kDevicesKey = "devices";
static constexpr const char *kPluggedKey = "plugged";
static constexpr const char *kBindingsKey = "bindings";

/** Loads the named mod pack, or none when no name is given. Fails fast on a bad pack. */
std::optional<dfs::ModPack> OptionsStore::select_mod(const std::filesystem::path &root,
                                                     const char *name) {
    if (!name) {
        return {};
    }
    auto pack = dfs::ModPack::load(root, name);
    if (!pack) {
        throw std::invalid_argument("Invalid mod pack. Check the directory and mod.json name.");
    }
    return pack;
}

/** Describes one table field as a ranged cvar so one rule checks every write. */
static dfs::Cvar cvar(const OptionsField &field) {
    return {field.key, field.min, field.max, field.step};
}

/** Accepts only the regions the disc layer knows, or none. */
static bool valid_region(const std::string &region) {
    return region.empty() || region == "us" || region == "eu";
}

/** Accepts only binding codes from zero up to the default binding. */
static bool valid_bindings(const decltype(TsOptions::bindings) &bindings) {
    for (const auto &scheme : bindings) {
        for (const auto &action : scheme) {
            for (int code : action) {
                if (code < 0 || code > TsOptions::default_binding) {
                    return false;
                }
            }
        }
    }
    return true;
}

/** Checks every field against its range, the device ids, the binding codes and the region. */
static bool valid(const TsOptions &value) {
    if (!valid_region(value.diag_region)) {
        return false;
    }
    for (const auto &field : options_fields()) {
        if (!cvar(field).accepts(value.*field.member)) {
            return false;
        }
    }
    for (int device : value.devices) {
        if (device < -1) {
            return false;
        }
    }
    return valid_bindings(value.bindings);
}

/** Writes every option as one settings.json document. */
std::string options_to_json(const TsOptions &options) {
    json value = {{kDevicesKey, options.devices},
                  {kPluggedKey, options.plugged},
                  {kBindingsKey, options.bindings}};
    for (const auto &field : options_fields()) {
        value[field.key] = options.*field.member;
    }
    for (const auto &text : options_texts()) {
        value[text.key] = options.*text.member;
    }
    return value.dump(2) + '\n';
}

/** Reads a whole number that fits an int, or throws out_of_range. */
static void decode(const json &value, int &out) {
    if (!value.is_number_integer() ||
        (value.is_number_unsigned() && value.get<uint64_t>() > std::numeric_limits<int>::max())) {
        throw std::out_of_range("Invalid settings integer");
    }
    auto number = value.get<int64_t>();
    if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) {
        throw std::out_of_range("Invalid settings integer");
    }
    out = static_cast<int>(number);
}
/** Reads a text value, or throws out_of_range when the value is not a string. */
static void decode(const json &value, std::string &out) {
    if (!value.is_string()) {
        throw std::out_of_range("Invalid settings text");
    }
    out = value.get<std::string>();
}
/** Reads a true or false value, and json throws when the value is not a boolean. */
static void decode(const json &value, bool &out) {
    out = value.get<bool>();
}
/** Reads a list of exactly N items, or throws out_of_range for any other length. */
template <class T, size_t N> static void decode(const json &value, std::array<T, N> &out) {
    if (!value.is_array() || value.size() != N) {
        throw std::out_of_range("Invalid settings array");
    }
    for (size_t i = 0; i < N; ++i) {
        decode(value.at(i), out[i]);
    }
}

/** Reads settings.json text over the given options. Returns false and keeps them on any error. */
bool options_from_json(const std::string &text, TsOptions &options) {
    try {
        const auto value = json::parse(text);
        if (!value.is_object()) {
            return false;
        }
        TsOptions parsed = options;
        for (const auto &field : options_fields()) {
            if (value.contains(field.key)) {
                int number;
                decode(value.at(field.key), number);
                if (!cvar(field).set(parsed.*field.member, number)) {
                    return false;
                }
            }
        }
        for (const auto &entry : options_texts()) {
            if (value.contains(entry.key)) {
                decode(value.at(entry.key), parsed.*entry.member);
            }
        }
        if (value.contains(kDevicesKey)) {
            decode(value.at(kDevicesKey), parsed.devices);
        }
        if (value.contains(kPluggedKey)) {
            decode(value.at(kPluggedKey), parsed.plugged);
        }
        if (value.contains(kBindingsKey)) {
            decode(value.at(kBindingsKey), parsed.bindings);
        }
        if (!valid(parsed)) {
            return false;
        }
        options = parsed;
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

/** Opens the store over the user folder. Apply and restore come as a pair or not at all. */
OptionsStore::OptionsStore(std::filesystem::path root, Apply apply, Restore restore)
    : files_(root / dfs::user_dir_name), apply_(std::move(apply)), restore_(std::move(restore)) {
    if (bool(apply_) != bool(restore_)) {
        throw std::invalid_argument("Options apply requires restore");
    }
}

/** Loads settings.json over the defaults and applies it. Returns the refusal, empty on success. */
std::string OptionsStore::load(TsOptions defaults) {
    std::string text;
    auto result = files_.load("settings.json", text);
    if (result == dfs::sys::Read::error) {
        return "Cannot read settings.json";
    }
    if (result == dfs::sys::Read::ok && !options_from_json(text, defaults)) {
        return "Invalid settings.json";
    }
    if (apply_) {
        auto refusal = apply_(defaults, effective_);
        if (!refusal.empty()) {
            restore_(effective_);
            return refusal;
        }
    }
    effective_ = defaults;
    return {};
}

/** Applies and saves a requested change, restoring the old state when either step fails. */
std::string OptionsStore::request(const TsOptions &requested) {
    if (!valid(requested)) {
        return "Invalid settings value";
    }
    if (requested == effective_) {
        return {};
    }
    const auto data = options_to_json(requested);
    if (apply_) {
        auto refusal = apply_(requested, effective_);
        if (!refusal.empty()) {
            restore_(effective_);
            return refusal;
        }
    }
    if (!files_.save("settings.json", data)) {
        if (restore_) {
            restore_(effective_);
        }
        return "Cannot save settings.json";
    }
    effective_ = requested;
    return {};
}
