// SPDX-License-Identifier: GPL-3.0-or-later
/** The two cloud layers of the front end backdrop and the phase of their waves. */
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dfs::sys {
/** The lines of one field of the front end on an NTSC and on a PAL console. */
inline constexpr int kNtscFieldLines = 224;
inline constexpr int kPalFieldLines = 256;

/** The alpha of a cloud texel that counts as one, as on the console. More than this is denser. */
inline constexpr float kCloudFullAlpha = 128.0f;
/** The share of a side over which tile_alpha spreads the step across an edge. */
inline constexpr int kTileBandShare = 8;
/** The largest value of one byte of alpha. */
inline constexpr float kMaxAlphaByte = 255.0f;

/**
 * Takes the step out of a layer where it repeats: along every row and then every column, half of
 * the jump from the last value to the first is spread over a band at each end, fading inward. The
 * middle keeps its values. The disc clouds jump at their edges, which the console shows as a seam.
 */
inline void tile_alpha(std::span<uint8_t> plane, int width, int height) {
    const auto pass = [&](int lines, int length, int step, int stride) {
        const int band = length / kTileBandShare;
        for (int line = 0; line < lines; ++line) {
            const auto at = [&](int i) -> uint8_t & {
                return plane[static_cast<size_t>(line) * static_cast<size_t>(stride) +
                             static_cast<size_t>(i) * static_cast<size_t>(step)];
            };
            const float half = static_cast<float>(at(0) - at(length - 1)) * 0.5f;
            for (int k = 0; k < band; ++k) {
                const float part = half * (1.0f - static_cast<float>(k) / static_cast<float>(band));
                const auto moved = [](uint8_t value, float by) {
                    return static_cast<uint8_t>(
                        std::clamp(static_cast<float>(value) + by + 0.5f, 0.0f, kMaxAlphaByte));
                };
                at(k) = moved(at(k), -part);
                at(length - 1 - k) = moved(at(length - 1 - k), part);
            }
        }
    };
    pass(height, width, 1, width);
    pass(width, height, width, 1);
}

/** One cloud layer, RGBA8 with red in the low byte and alpha in the units of the console, both
 *  sides powers of two, so it repeats. */
struct CloudTexture {
    int width = 0;
    int height = 0;
    std::vector<uint32_t> texels;
};
/** The lower layer first: clouds.qpm and back1.qpm on the disc, or the two smoke textures the host
 *  makes without one. */
using CloudPair = std::array<CloudTexture, 2>;

/** Where the two waves stand, as the front end keeps them: the wave clock in seconds, the scroll of
 *  each layer in texture sizes and the lines of one field. */
struct CloudPhase {
    float time = 0.0f;
    float scroll_x1 = 0.0f;
    float scroll_y1 = 0.0f;
    float scroll_x2 = 0.0f;
    float scroll_y2 = 0.0f;
    int field_height = kNtscFieldLines;
    bool operator==(const CloudPhase &) const = default;
};
} // namespace dfs::sys
