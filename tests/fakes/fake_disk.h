// SPDX-License-Identifier: GPL-3.0-or-later
// The host disk of dfs::sys held in memory. fake_disk.cpp takes the place of sys_disk.cpp in a unit
// test, so no test that links it opens, reads or writes a file.
#pragma once
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace dfs::test {

/** Every file, folder and link of the fake disk, by its normal path. */
struct FakeDisk {
    std::map<std::string, std::string> files;
    std::set<std::string> folders{"/", "."};
    std::set<std::string> links;
    /** The files that only the user of the process can read. */
    std::set<std::string> owner_only;
    /** The file of the running program. */
    std::filesystem::path program = "/app/dutyfree2000";

    /** Writes a file and makes the folders above it. */
    void put(const std::filesystem::path &path, std::string_view bytes);
    /** Makes a folder and the folders above it. */
    void make_folders(const std::filesystem::path &path);
    /** Puts a link at a path. No call of the fake follows it. */
    void link(const std::filesystem::path &path);
    /** The bytes of a file, or an empty text when there is none. */
    std::string text(const std::filesystem::path &path) const;
    /** True when a file, folder or link is at the path. */
    bool has(const std::filesystem::path &path) const;
    /** Empties the disk. */
    void clear() {
        *this = FakeDisk{};
    }
};

/** The one fake disk of the test. */
FakeDisk &fake_disk();

} // namespace dfs::test
