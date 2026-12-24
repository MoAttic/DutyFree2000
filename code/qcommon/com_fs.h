// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The layered file view of packs and mods, a MoTechVfs over the host disk.
#include "sys/sys_motech.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
/** A file a layer holds, with the layer that wins. */
struct Resolved {
    std::filesystem::path file;
    size_t layer;
};

/** Ordered pack folders seen as one. A later layer overrides an earlier one. */
class Vfs {
  public:
    /** Creates a view with no layer. */
    Vfs();
    /** Puts a folder on top. False when it is not a plain folder. */
    [[nodiscard]] bool add(const std::string &name, const std::filesystem::path &dir);
    /** The names of the layers from lowest to highest priority. */
    std::vector<std::string> layers() const;
    /** The file of the highest layer that holds a lowercase pack path, or nothing. */
    std::optional<Resolved> resolve(std::string_view path) const;
    /** Every file of the merged view as a pack path. */
    std::vector<std::string> list() const;
    /** The names of the plain folders under a folder that are valid mod names, sorted. */
    std::vector<std::string> mod_folders(const std::filesystem::path &parent) const;
    /** The text of a JSON file of at most max bytes. Empty when it is absent, a link or not JSON.
     */
    std::optional<std::string> read_json(const std::filesystem::path &file, size_t max) const;
    /** True when no part of the path below a folder is a link. */
    bool contained(const std::filesystem::path &dir, std::string_view path) const;

  private:
    sys::HostFs files_;
    std::unique_ptr<MoTechVfs, decltype(&motech_vfs_destroy)> vfs_;
};
} // namespace dfs
