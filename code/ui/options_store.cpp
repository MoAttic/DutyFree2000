// SPDX-License-Identifier: GPL-3.0-or-later
#include "options_store.h"
#include <limits>
#include <nlohmann/json.hpp>

using nlohmann::json;

std::optional<dfs::ModPack> OptionsStore::select_mod(const std::filesystem::path &root,
                                                     const char *name) {
    if (!name)
        return {};
    auto pack = dfs::ModPack::load(root, name);
    if (!pack)
        throw std::invalid_argument("Invalid mod pack. Check the directory and mod.json name.");
    return pack;
}

static dfs::Cvar cvar(const OptionsField &field) {
    return {field.key, field.min, field.max, field.step};
}

static bool valid(const TsOptions &value) {
    for (const auto &field : options_fields()) {
        if (!cvar(field).accepts(value.*field.member))
            return false;
    }
    for (int device : value.devices)
        if (device < -1)
            return false;
    for (const auto &scheme : value.bindings)
        for (const auto &action : scheme)
            for (int code : action)
                if (code < 0 || code > 65535)
                    return false;
    return true;
}

std::string options_to_json(const TsOptions &options) {
    json value = {
        {"devices", options.devices}, {"plugged", options.plugged}, {"bindings", options.bindings}};
    for (const auto &field : options_fields())
        value[field.key] = options.*field.member;
    return value.dump(2) + '\n';
}

static void decode(const json &value, int &out) {
    if (!value.is_number_integer() ||
        (value.is_number_unsigned() && value.get<uint64_t>() > std::numeric_limits<int>::max()))
        throw std::out_of_range("Invalid settings integer");
    auto number = value.get<int64_t>();
    if (number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max())
        throw std::out_of_range("Invalid settings integer");
    out = static_cast<int>(number);
}
static void decode(const json &value, bool &out) {
    out = value.get<bool>();
}
template <class T, size_t N> static void decode(const json &value, std::array<T, N> &out) {
    if (!value.is_array() || value.size() != N)
        throw std::out_of_range("Invalid settings array");
    for (size_t i = 0; i < N; ++i)
        decode(value.at(i), out[i]);
}

bool options_from_json(const std::string &text, TsOptions &options) {
    try {
        const auto value = json::parse(text);
        if (!value.is_object())
            return false;
        TsOptions parsed = options;
        for (const auto &field : options_fields())
            if (value.contains(field.key)) {
                int number;
                decode(value.at(field.key), number);
                if (!cvar(field).set(parsed.*field.member, number))
                    return false;
            }
        if (value.contains("devices"))
            decode(value.at("devices"), parsed.devices);
        if (value.contains("plugged"))
            decode(value.at("plugged"), parsed.plugged);
        if (value.contains("bindings"))
            decode(value.at("bindings"), parsed.bindings);
        if (!valid(parsed))
            return false;
        options = parsed;
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

OptionsStore::OptionsStore(std::filesystem::path dir, Apply apply, Restore restore)
    : files_(std::move(dir)), apply_(std::move(apply)), restore_(std::move(restore)) {
    if (bool(apply_) != bool(restore_))
        throw std::invalid_argument("Options apply requires restore");
}

std::string OptionsStore::load(TsOptions defaults) {
    std::string text;
    auto result = files_.load("settings.json", text);
    if (result == dfs::sys::Read::error)
        return "Cannot read settings.json";
    if (result == dfs::sys::Read::ok && !options_from_json(text, defaults))
        return "Invalid settings.json";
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

std::string OptionsStore::request(const TsOptions &requested) {
    if (!valid(requested))
        return "Invalid settings value";
    if (requested == effective_)
        return {};
    const auto data = options_to_json(requested);
    if (apply_) {
        auto refusal = apply_(requested, effective_);
        if (!refusal.empty()) {
            restore_(effective_);
            return refusal;
        }
    }
    if (!files_.save("settings.json", data)) {
        if (restore_)
            restore_(effective_);
        return "Cannot save settings.json";
    }
    effective_ = requested;
    return {};
}
