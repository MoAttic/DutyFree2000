// SPDX-License-Identifier: GPL-3.0-or-later
// The one seam between the setup, launch and release code and the files of the host. host.cpp is
// the real one. A unit test links its own definitions, which hold every file in memory.
#pragma once
#include <cstdint>
#include <filesystem>
#include <istream>
#include <memory>
#include <ostream>
#include <vector>

namespace df::host {

/** True for a regular file, following links. False when it cannot be read. */
bool is_file(const std::filesystem::path &path);
/** True for a real folder, never a link or a reparse point. */
bool is_dir(const std::filesystem::path &path);
/** True for a link. */
bool is_link(const std::filesystem::path &path);
/** True when anything is at the path. */
bool exists(const std::filesystem::path &path);
/** The bytes of a file. Throws when there is none. */
uint64_t size(const std::filesystem::path &path);
/** The bytes a user can still write on the disk that holds a folder. Throws when it cannot tell. */
uint64_t free_space(const std::filesystem::path &folder);
/** Opens a file to read. A failed open or read throws std::ios_base::failure. */
std::unique_ptr<std::istream> open_read(const std::filesystem::path &path);
/** Replaces a file. A failed open or write throws std::ios_base::failure. */
std::unique_ptr<std::ostream> create(const std::filesystem::path &path);
/** Makes one folder. False when a folder is already there. */
bool make_dir(const std::filesystem::path &path);
/** Makes a folder and every missing folder above it. */
void make_dirs(const std::filesystem::path &path);
/** Moves a file or folder. */
void rename(const std::filesystem::path &from, const std::filesystem::path &to);
/** Moves a file or folder back on a failure path, where a second error changes nothing. */
void rename_back(const std::filesystem::path &from, const std::filesystem::path &to) noexcept;
/** Deletes a tree as far as the host allows. */
void remove_all(const std::filesystem::path &path) noexcept;
/** The entries of a folder. */
std::vector<std::filesystem::path> list(const std::filesystem::path &folder);
/** Copies a file or tree and keeps its links. */
void copy_tree(const std::filesystem::path &from, const std::filesystem::path &to);
/** Copies one file over any file at the destination. */
void copy_file(const std::filesystem::path &from, const std::filesystem::path &to);
/** Lets the owner run a file. */
void add_owner_exec(const std::filesystem::path &path);
/** The path with every link resolved. Throws when there is none. */
std::filesystem::path canonical(const std::filesystem::path &path);
/** Makes a folder the working folder. False when it cannot. */
bool change_dir(const std::filesystem::path &path);

} // namespace df::host
