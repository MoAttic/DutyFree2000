// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
/** An open asset file that closes itself. Null means the asset is absent. */
using Asset = std::unique_ptr<std::FILE, int (*)(std::FILE *)>;
/** True for a mod name of letters, digits, dash and underscore that starts with a letter or digit.
 */
bool valid_mod_name(std::string_view name);
/** True for a relative path of plain components with no dot, no dot dot and no separator tricks. */
bool valid_asset_path(std::string_view path);
/** Opens a file under a root without following links. Missing files return null. Unsafe paths and
 * I/O errors throw. */
Asset open_asset(const std::filesystem::path &root, std::string_view path);

/**
 * A mod pack: a directory whose mod.json holds only {"name":"<name>"} in at most 4096 bytes.
 * Loose files mirror disc paths beneath the pack directory with exact case.
 */
class ModPack {
    std::filesystem::path root_;
    std::string name_;
    ModPack(std::filesystem::path root, std::string name)
        : root_(std::move(root)), name_(std::move(name)) {}

  public:
    /** Loads the named pack from under a root. Empty when it is missing or its manifest is bad. */
    static std::optional<ModPack> load(const std::filesystem::path &root, std::string_view name);
    /** The sorted names of the valid packs under a root. */
    static std::vector<std::string> discover(const std::filesystem::path &root);
    /** The pack name. */
    const std::string &name() const {
        return name_;
    }
    /** Opens a loose file of the pack. The manifest itself is never served. */
    Asset lookup(std::string_view path) const;
};
} // namespace dfs
