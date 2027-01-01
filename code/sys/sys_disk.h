// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The folder and file facts of the host disk, which the MoTech file table is built from. read_file
// and write_atomic of sys_public.h and the opens of sys_asset.h are in sys_disk.cpp as well.
#include "sys_motech.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace dfs::sys {
/** Tells what lives at a host path without following a link. */
MoTechFsKind path_kind(const std::filesystem::path &path);
/** True for a regular file, following links. False when the host cannot tell. */
bool is_file(const std::filesystem::path &path);
/** The size of a file, or nothing when the host cannot tell it. */
std::optional<std::uintmax_t> file_bytes(const std::filesystem::path &path);
/** Makes one folder when its parent is there. path_kind tells whether it now exists. */
void make_folder(const std::filesystem::path &path);
/** Adds the names inside a folder. False when the folder cannot be read to its end. */
[[nodiscard]] bool list_names(const std::filesystem::path &path,
                              std::vector<std::filesystem::path> &names);
/** The absolute path with every link resolved. Throws when nothing is at the path. */
std::filesystem::path real_path(const std::filesystem::path &path);
/** Removes a file or a folder with all it holds. False when the host refuses. */
[[nodiscard]] bool remove_tree(const std::filesystem::path &path);
/** Moves a file to another path of the same volume in one step and replaces the file there. False
 *  when the host refuses, and then both stay as they were. */
[[nodiscard]] bool move_file(const std::filesystem::path &from, const std::filesystem::path &to);
/** Replaces a file in one step with one that only the user of the process can read, and makes the
 *  folders above it. Answers a MoTech status. */
[[nodiscard]] int write_private(const std::filesystem::path &path, std::string_view bytes);
/** Makes a folder and every folder above it. False when the host refuses. */
[[nodiscard]] bool make_folders(const std::filesystem::path &path);
/** The file of the running program with every link resolved, or nothing when the host cannot
 *  tell it. */
std::filesystem::path executable_path();
} // namespace dfs::sys
