// SPDX-License-Identifier: GPL-3.0-or-later
// The QPM texture format of the disc: three text lines, then for an indexed texture a palette of
// 256 RGBA colors, then every mip level from the largest. Q6 holds RGBA pixels, Q8 and M8 hold
// indices.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace df::qpm {

/** Bytes of one palette color and of one direct pixel. */
inline constexpr uint32_t kColorBytes = 4;

/** A checked texture. palette and pixels point into the bytes that were parsed. */
struct Texture {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t levels = 1;
    uint32_t colors = 0;              /**< 256 for an indexed texture, else 0. */
    std::span<const uint8_t> palette; /**< colors times kColorBytes bytes. */
    std::span<const uint8_t> pixels;  /**< Every level, the largest first. */
    uint8_t blanks = 0;               /**< The blanks that end the last text line. */
};

/** Reads a texture. Throws std::runtime_error for a bad header or a length that differs from it. */
Texture parse(std::span<const uint8_t> data);

} // namespace df::qpm
