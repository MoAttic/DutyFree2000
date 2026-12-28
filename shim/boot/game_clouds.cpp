// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_clouds.h"
#include "iop/cd.h"
#include "level/cloud_textures.h"
#include <optional>
#include <stdexcept>
#include <vector>

namespace {
constexpr size_t kSectorBytes = 2048;

/** A byte range of the file that starts at a sector. */
std::vector<uint8_t> read_range(uint32_t start, size_t offset, size_t size) {
    const size_t skip = offset % kSectorBytes;
    const size_t sectors = (skip + size + kSectorBytes - 1) / kSectorBytes;
    std::vector<uint8_t> raw(sectors * kSectorBytes);
    const auto lsn = static_cast<uint32_t>(start + offset / kSectorBytes);
    if (cd_read_sectors(lsn, static_cast<uint32_t>(sectors), raw.data()) != sectors) {
        throw std::runtime_error("The disc ends inside the front end pack");
    }
    return {raw.begin() + static_cast<std::ptrdiff_t>(skip),
            raw.begin() + static_cast<std::ptrdiff_t>(skip + size)};
}

/** Reads the layers when the front end pack is there. */
std::optional<dfs::sys::CloudPair> read_layers() {
    uint32_t size = 0, start = 0;
    if (!cd_find_file(df::level::kCloudPack, &size, &start, nullptr)) {
        return std::nullopt;
    }
    return df::level::read_clouds(
        [start](size_t offset, size_t length) { return read_range(start, offset, length); }, size);
}
} // namespace

const dfs::sys::CloudPair *game_menu_clouds() {
    // Kept once found, since the renderer holds on to the pointer.
    static std::optional<dfs::sys::CloudPair> layers;
    if (!layers) {
        layers = read_layers();
    }
    return layers ? &*layers : nullptr;
}
