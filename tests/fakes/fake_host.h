// SPDX-License-Identifier: GPL-3.0-or-later
// The files of a host held in memory. fake_host.cpp defines df::host for a unit test, so no test
// that links it reads or writes a disk.
#pragma once
#include "host.h"
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <string>

namespace df::host {

/** Every file, folder and link of the fake host. */
struct FakeDisk {
    std::map<std::filesystem::path, std::string> files;
    std::set<std::filesystem::path> folders{"/"};
    std::set<std::filesystem::path> links;
    std::set<std::filesystem::path> runnable;
    std::filesystem::path working = "/";
    /** The free bytes every folder reports. A test lowers it to fill the disk. */
    uint64_t available = std::numeric_limits<uint64_t>::max();

    /** Writes a file and makes the folders above it. */
    void put(const std::filesystem::path &path, const std::string &bytes);
    /** The bytes of a file, or an empty text when there is none. */
    std::string text(const std::filesystem::path &path) const;
    /** True when a file, folder or link is at the path. */
    bool has(const std::filesystem::path &path) const;
    /** Makes a folder and the folders above it. */
    void make_folder(const std::filesystem::path &path) {
        df::host::make_dirs(path);
    }
    /** Removes a tree. */
    void remove_tree(const std::filesystem::path &path) {
        df::host::remove_all(path);
    }
    /** Empties the host. */
    void clear() {
        *this = FakeDisk{};
    }
};

/** The one fake host of the test. */
FakeDisk &fake_disk();

} // namespace df::host
