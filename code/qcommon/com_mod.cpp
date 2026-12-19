// SPDX-License-Identifier: GPL-3.0-or-later
#include "com_mod.h"
#include <algorithm>
#include <cstring>
#include <nlohmann/json.hpp>

namespace dfs {
namespace fs = std::filesystem;

bool valid_mod_name(std::string_view name) {
    auto alnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    return !name.empty() && name.size() <= 64 && alnum(name.front()) &&
           std::all_of(name.begin(), name.end(),
                       [&](char c) { return alnum(c) || c == '-' || c == '_'; });
}

std::optional<ModPack> ModPack::load(const fs::path &root, std::string_view name) {
    if (!valid_mod_name(name))
        return {};
    ModPack pack(root, std::string(name));
    auto file = open_asset(root, pack.name_ + "/mod.json");
    if (!file)
        return {};
    char bytes[4097];
    auto size = std::fread(bytes, 1, sizeof bytes, file.get());
    if (size == sizeof bytes || std::ferror(file.get()) || std::memchr(bytes, 0, size))
        return {};
    using json = nlohmann::json;
    int keys = 0;
    auto count = [&](int depth, json::parse_event_t event, json &) {
        if (depth > 1)
            throw std::invalid_argument("Nested mod manifest");
        if (event == json::parse_event_t::key)
            ++keys;
        return true;
    };
    try {
        auto value = json::parse(bytes, bytes + size, count, false);
        if (keys == 1 && value.contains("name") && value["name"] == pack.name_)
            return pack;
    } catch (const std::invalid_argument &) {
    }
    return {};
}

std::vector<std::string> ModPack::discover(const fs::path &root) {
    std::vector<std::string> names;
    if (!fs::is_directory(fs::symlink_status(root)))
        return names;
    for (const auto &entry : fs::directory_iterator(root)) {
        auto name = entry.path().filename().string();
        if (!fs::is_directory(entry.symlink_status()))
            continue;
        try {
            if (load(root, name))
                names.push_back(name);
        } catch (const std::system_error &) {
            // A refused link or unreadable pack does not hide its siblings.
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

Asset ModPack::lookup(std::string_view path) const {
    if (!valid_asset_path(path))
        throw std::invalid_argument("Invalid mod asset path");
    if (path == "mod.json")
        return {nullptr, std::fclose};
    return open_asset(root_, name_ + "/" + std::string(path));
}
} // namespace dfs
