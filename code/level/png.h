// SPDX-License-Identifier: GPL-3.0-or-later
// The one kind of PNG the cursors and the open pack use: 8 bits a channel, red, green, blue and
// alpha, not interlaced.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace df::png {

/** The most pixels of one side. */
inline constexpr uint32_t kMaxSide = 1024;

/** A decoded picture, 4 bytes a pixel in the order red, green, blue and alpha. */
struct Picture {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
    /** What the disc held and the picture does not show. It lies in the private chunk dfHD, which
     *  the PNG rules tell a paint program to drop from a picture it changed. */
    std::vector<uint8_t> hidden{};
};

/** Decodes a picture. Throws std::runtime_error when it is broken or of another kind. */
Picture decode(std::span<const uint8_t> file);
/** The file of a picture, stored without compression. Throws std::runtime_error when a side is 0 or
 *  above the most, or when the pixels do not fill the sides. */
std::vector<uint8_t> encode(const Picture &picture);

} // namespace df::png
