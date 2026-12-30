// SPDX-License-Identifier: GPL-3.0-or-later
// Reads files of the disc that is mounted, where a mod in use answers before the disc.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dfs {

/** A file of the disc or of the mod in use: where it starts and how long it is. */
struct DiscFile {
    uint32_t start = 0;
    uint32_t size = 0;
};

/** Finds a file. A mod answers before the disc. */
std::optional<DiscFile> find_disc_file(const std::string &path);

/** A byte range of a file. Throws std::runtime_error when the disc ends inside it. */
std::vector<uint8_t> read_disc_range(const DiscFile &file, size_t offset, size_t size);

} // namespace dfs
