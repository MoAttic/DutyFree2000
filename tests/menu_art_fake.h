// SPDX-License-Identifier: GPL-3.0-or-later
/** Made up menu art for tests, so that none needs a disc. Every letter is one solid box of 10 units
 *  by 12 lines with one unit after it, and a space is 6 units wide. */
#pragma once
#include "sys/sys_menu_art.h"
#include <algorithm>
#include <cmath>
#include <optional>

/** The width of a letter of the made up fonts, what its advance adds, and the width of a space. */
inline constexpr int kFakeLetter = 10, kFakeBearing = 1, kFakeSpace = 6;
/** The texels of the clear border of the one shape, of the shape and of the whole field. */
inline constexpr int kFakeClear = 4, kFakeWide = 20, kFakeHigh = 40, kFakeField = 64;

/** Makes the art. */
inline dfs::sys::MenuArt fake_art() {
    using namespace dfs::sys;
    MenuArt art;
    art.spread = float(kFakeClear);
    art.field = {kFakeField, kFakeField, {}};
    for (int y = 0; y < kFakeField; ++y) {
        for (int x = 0; x < kFakeField; ++x) {
            const float px = float(x) + 0.5f - float(kFakeClear);
            const float py = float(y) + 0.5f - float(kFakeClear);
            const float inside =
                std::min({px, float(kFakeWide) - px, py, float(kFakeHigh) - py}) / art.spread;
            const auto level =
                uint32_t(std::lround(127.5f + 127.5f * std::clamp(inside, -1.f, 1.f)));
            art.field.texels.push_back(0x00ffffffu | level << 24u);
        }
    }
    const float unit = float(kFakeLetter) / float(kFakeWide);
    const float down = 12.0f * kMenuLine / float(kFakeHigh);
    const float border = float(kFakeClear);
    const MenuShape box{{0, 0, float(kFakeWide) + 2 * border, float(kFakeHigh) + 2 * border},
                        {-border * unit, -border * down, (float(kFakeWide) + 2 * border) * unit,
                         (float(kFakeHigh) + 2 * border) * down}};
    for (MenuFont &font : art.fonts) {
        font.letters.fill({box, kFakeLetter, kFakeBearing, 0, 0});
        font.letters[0] = {{}, kFakeSpace, 0, 0, 0};
    }
    art.left_arrow = art.right_arrow = box;
    art.frame = {24, 24, std::vector<uint32_t>(size_t{24} * 24, 0xff808080u)};
    return art;
}

/** Gives the menus the made up art. Only the first cursor style has pictures. */
inline void use_fake_art() {
    dfs::sys::use_menu_art({fake_art, [](int style) -> std::optional<dfs::sys::MenuImage> {
                                if (style != 0) {
                                    return std::nullopt;
                                }
                                return dfs::sys::MenuImage{
                                    256, 224, std::vector<uint32_t>(size_t{256} * 224, ~0u)};
                            }});
}
