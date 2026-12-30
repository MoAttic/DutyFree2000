// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/disc_files.h"
#include "iop/cd.h"
#include <stdexcept>

namespace dfs {
namespace {
constexpr size_t kSectorBytes = 2048;
} // namespace

std::optional<DiscFile> find_disc_file(const std::string &path) {
    DiscFile out;
    if (!cd_find_file(path.c_str(), &out.size, &out.start, nullptr)) {
        return std::nullopt;
    }
    return out;
}

std::vector<uint8_t> read_disc_range(const DiscFile &file, size_t offset, size_t size) {
    const size_t skip = offset % kSectorBytes;
    const size_t sectors = (skip + size + kSectorBytes - 1) / kSectorBytes;
    std::vector<uint8_t> raw(sectors * kSectorBytes);
    const auto lsn = static_cast<uint32_t>(file.start + offset / kSectorBytes);
    if (cd_read_sectors(lsn, static_cast<uint32_t>(sectors), raw.data()) != sectors) {
        throw std::runtime_error("The disc ends inside a file");
    }
    return {raw.begin() + static_cast<std::ptrdiff_t>(skip),
            raw.begin() + static_cast<std::ptrdiff_t>(skip + size)};
}

} // namespace dfs
