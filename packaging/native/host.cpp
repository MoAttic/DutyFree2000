// SPDX-License-Identifier: GPL-3.0-or-later
#include "host.h"
#include <fstream>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace df::host {

bool is_file(const fs::path &path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool is_dir(const fs::path &path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return false;
    }
#endif
    std::error_code error;
    return fs::is_directory(fs::symlink_status(path, error));
}

bool is_link(const fs::path &path) {
    std::error_code error;
    return fs::is_symlink(path, error);
}

bool exists(const fs::path &path) {
    return fs::exists(path);
}

uint64_t size(const fs::path &path) {
    return fs::file_size(path);
}

std::unique_ptr<std::istream> open_read(const fs::path &path) {
    auto stream = std::make_unique<std::ifstream>();
    stream->exceptions(std::ios::badbit | std::ios::failbit);
    stream->open(path, std::ios::binary);
    return stream;
}

std::unique_ptr<std::ostream> create(const fs::path &path) {
    auto stream = std::make_unique<std::ofstream>();
    stream->exceptions(std::ios::badbit | std::ios::failbit);
    stream->open(path, std::ios::binary);
    return stream;
}

uint64_t free_space(const fs::path &folder) {
    return fs::space(folder).available;
}

bool make_dir(const fs::path &path) {
    return fs::create_directory(path);
}

void make_dirs(const fs::path &path) {
    fs::create_directories(path);
}

void rename(const fs::path &from, const fs::path &to) {
    fs::rename(from, to);
}

void rename_back(const fs::path &from, const fs::path &to) noexcept {
    std::error_code ignored;
    fs::rename(from, to, ignored);
}

void remove_all(const fs::path &path) noexcept {
    std::error_code ignored;
    fs::remove_all(path, ignored);
}

std::vector<fs::path> list(const fs::path &folder) {
    std::vector<fs::path> entries;
    for (const auto &entry : fs::directory_iterator(folder)) {
        entries.push_back(entry.path());
    }
    return entries;
}

void copy_tree(const fs::path &from, const fs::path &to) {
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
}

void copy_file(const fs::path &from, const fs::path &to) {
    fs::copy_file(from, to, fs::copy_options::overwrite_existing);
}

void add_owner_exec(const fs::path &path) {
    fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
}

fs::path canonical(const fs::path &path) {
    return fs::canonical(path);
}

bool change_dir(const fs::path &path) {
    std::error_code error;
    fs::current_path(path, error);
    return !error;
}

} // namespace df::host
