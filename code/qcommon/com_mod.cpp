// SPDX-License-Identifier: GPL-3.0-or-later
// Mod packs: name rules, manifest checking, discovery and loose file lookup.
#include "com_mod.h"
#include <algorithm>
#include <cstring>
#include <nlohmann/json.hpp>

namespace dfs {
namespace fs = std::filesystem;

namespace {
constexpr size_t kModNameMax = 64;
constexpr size_t kManifestMaxBytes = 4096;

/** True for an ASCII letter or digit. */
bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/** Reads the manifest into text. False when it is too long, unreadable or holds a zero byte. */
bool read_manifest(std::FILE *file, std::string &text) {
    std::array<char, kManifestMaxBytes + 1> bytes{};
    const auto size = std::fread(bytes.data(), 1, bytes.size(), file);
    if (size == bytes.size() || std::ferror(file) != 0 ||
        std::memchr(bytes.data(), 0, size) != nullptr) {
        return false;
    }
    text.assign(bytes.data(), size);
    return true;
}

/** True when the manifest is a flat object whose only key is name and it equals the pack name. */
bool manifest_names(const std::string &text, const std::string &name) {
    using json = nlohmann::json;
    int keys = 0;
    auto count = [&keys](int depth, json::parse_event_t event, json &) {
        if (depth > 1) {
            throw std::invalid_argument("Nested mod manifest");
        }
        if (event == json::parse_event_t::key) {
            ++keys;
        }
        return true;
    };
    try {
        auto value = json::parse(text.begin(), text.end(), count, false);
        return keys == 1 && value.contains("name") && value["name"] == name;
    } catch (const std::invalid_argument &) {
        return false;
    }
}

/** True when the pack loads. A refused link or unreadable pack does not hide its siblings. */
bool loads(const fs::path &root, const std::string &name) {
    try {
        return ModPack::load(root, name).has_value();
    } catch (const std::system_error &) {
        return false;
    }
}
} // namespace

bool valid_mod_name(std::string_view name) {
    return !name.empty() && name.size() <= kModNameMax && alnum(name.front()) &&
           std::all_of(name.begin(), name.end(),
                       [](char c) { return alnum(c) || c == '-' || c == '_'; });
}

std::optional<ModPack> ModPack::load(const fs::path &root, std::string_view name) {
    if (!valid_mod_name(name)) {
        return {};
    }
    ModPack pack(root, std::string(name));
    auto file = sys::open_asset(root, pack.name_ + "/mod.json");
    std::string text;
    if (!file || !read_manifest(file.get(), text) || !manifest_names(text, pack.name_)) {
        return {};
    }
    return pack;
}

std::vector<std::string> ModPack::discover(const fs::path &root) {
    std::vector<std::string> names;
    if (!fs::is_directory(fs::symlink_status(root))) {
        return names;
    }
    for (const auto &entry : fs::directory_iterator(root)) {
        auto name = entry.path().filename().string();
        if (!fs::is_directory(entry.symlink_status())) {
            continue;
        }
        if (loads(root, name)) {
            names.push_back(name);
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

sys::Asset ModPack::lookup(std::string_view path) const {
    if (!sys::valid_asset_path(path)) {
        throw std::invalid_argument("Invalid mod asset path");
    }
    if (path == "mod.json") {
        return {nullptr, std::fclose};
    }
    return sys::open_asset(root_, name_ + "/" + std::string(path));
}
} // namespace dfs
