// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_image_native.h"
#include "sys/sys_clouds.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {
/** The longest texture path read from the guest. */
constexpr uint32_t kPathBytes = 64;

/** The fields of the image record that imageLoad fills. */
constexpr uint32_t kImageHeightOffset = 2, kImagePixelsOffset = 20, kImageColorsOffset = 28,
                   kImageFlagsOffset = 36;
constexpr uint8_t kPalettedImage = 1;
constexpr uint32_t kPaletteColors = 256, kColorBytes = 4, kAlphaByte = 3;

/** The bits of a color index that keep their place in the console palette, and the two that swap.
 */
constexpr uint32_t kKeptIndexBits = 0xE7u, kLowSwapIndexBit = 0x08u, kHighSwapIndexBit = 0x10u;

/** The place in the console palette of a color index: the console swaps index bits 3 and 4. */
constexpr uint32_t palette_slot(uint32_t index) {
    return (index & kKeptIndexBits) | ((index & kLowSwapIndexBit) << 1u) |
           ((index & kHighSwapIndexBit) >> 1u);
}
} // namespace

/** Loads an image as the game does, and takes the edge step out of the two wallpaper clouds
 *  before they go to the GS, so their repeats show no seam. */
void ImageUnit::imageLoad() {
    const uint32_t record = arg(1);
    const char *path = memory<char>(arg(0), kPathBytes);
    const std::string_view name(path, strnlen(path, kPathBytes));
    const bool cloud = name.ends_with("misc/clouds.qpm") || name.ends_with("misc/back1.qpm");
    runBody();
    if (!cloud || (*memory<uint8_t>(record + kImageFlagsOffset) & kPalettedImage) == 0) {
        return;
    }
    const int width = *memory<uint16_t>(record);
    const int height = *memory<uint16_t>(record + kImageHeightOffset);
    const uint32_t count = static_cast<uint32_t>(width) * static_cast<uint32_t>(height);
    uint8_t *pixels = memory<uint8_t>(word(record + kImagePixelsOffset), count);
    const uint8_t *colors =
        memory<uint8_t>(word(record + kImageColorsOffset), kPaletteColors * kColorBytes);
    std::array<uint8_t, kPaletteColors> alpha_of{};
    for (uint32_t i = 0; i < kPaletteColors; ++i) {
        alpha_of[i] = colors[palette_slot(i) * kColorBytes + kAlphaByte];
    }
    std::vector<uint8_t> alpha(count);
    for (uint32_t i = 0; i < count; ++i) {
        alpha[i] = alpha_of[pixels[i]];
    }
    dfs::sys::tile_alpha(alpha, width, height);
    // The clouds are white, so the color of the nearest alpha stands for a changed one.
    for (uint32_t i = 0; i < count; ++i) {
        if (alpha[i] == alpha_of[pixels[i]]) {
            continue;
        }
        const auto nearest =
            std::min_element(alpha_of.begin(), alpha_of.end(), [&](uint8_t a, uint8_t b) {
                return std::abs(a - alpha[i]) < std::abs(b - alpha[i]);
            });
        pixels[i] = static_cast<uint8_t>(nearest - alpha_of.begin());
    }
}
