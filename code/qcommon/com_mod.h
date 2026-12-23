// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_asset.h"
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
/** True for a mod name of letters, digits, dash and underscore that starts with a letter or digit.
 */
bool valid_mod_name(std::string_view name);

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
    sys::Asset lookup(std::string_view path) const;
};
} // namespace dfs
