// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace dfs {
using Asset = std::unique_ptr<std::FILE, int (*)(std::FILE *)>;
bool valid_mod_name(std::string_view name);
bool valid_asset_path(std::string_view path);
// Missing files return null. Unsafe paths and I/O errors throw.
Asset open_asset(const std::filesystem::path &root, std::string_view path);

// mods/<name>/mod.json holds only {"name":"<name>"} in at most 4096 bytes.
// Loose files mirror disc paths beneath the pack directory with exact case.
class ModPack {
    std::filesystem::path root_;
    std::string name_;
    ModPack(std::filesystem::path root, std::string name)
        : root_(std::move(root)), name_(std::move(name)) {}

  public:
    static std::optional<ModPack> load(const std::filesystem::path &root, std::string_view name);
    static std::vector<std::string> discover(const std::filesystem::path &root);
    const std::string &name() const {
        return name_;
    }
    Asset lookup(std::string_view path) const;
};
} // namespace dfs
