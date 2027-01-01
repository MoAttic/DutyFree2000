// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_asset.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
class Vfs;

/** True for a mod name of at most 64 lowercase letters, digits, dashes and underscores. */
bool valid_mod_name(std::string_view name);

/** True when the named mod under a folder loads. A bad one does not throw. */
bool mod_loads(const std::filesystem::path &root, const std::string &name);

/**
 * A mod pack: a folder whose mod.json holds only {"name":"<name>"} in at most 4096 bytes. Loose
 * files mirror disc paths beneath the folder in lowercase, so PAK/MISC.PAK is pak/misc.pak.
 */
class ModPack {
    std::filesystem::path root_;
    std::string name_;
    std::shared_ptr<const Vfs> files_;
    ModPack(std::filesystem::path root, std::string name, std::shared_ptr<const Vfs> files)
        : root_(std::move(root)), name_(std::move(name)), files_(std::move(files)) {}

  public:
    /** Loads the named pack from under a folder. Empty when it is missing or its manifest is bad.
     *  Throws and names the file when the pack holds a path that is not a lowercase pack path. */
    static std::optional<ModPack> load(const std::filesystem::path &root, std::string_view name);
    /** The sorted names of the valid packs under a folder. */
    static std::vector<std::string> discover(const std::filesystem::path &root);
    /** The pack name. */
    const std::string &name() const {
        return name_;
    }
    /** Every file of the pack as a pack path. */
    std::vector<std::string> files() const;
    /** Opens the loose file that overrides a disc path in any case. The manifest itself is never
     *  served. A path that crosses a link throws. */
    sys::Asset lookup(std::string_view path) const;
};

/** The mods of a launch, lowest priority first. */
using ModSet = std::vector<ModPack>;

/**
 * The mods that a launch uses from under a folder, which is user/mods of the data folder. A name
 * selects that mod alone, and one that does not load throws. Without a name every mod folder is
 * used in name order, and one that does not load is named on the error output and left out, as the
 * start audit treats a mod as optional.
 */
ModSet load_mods(const std::filesystem::path &root, const std::string &selected);

/** Opens the loose file of the highest mod that overrides a disc path, or nothing. */
sys::Asset lookup_mods(const ModSet &mods, std::string_view path);
} // namespace dfs
