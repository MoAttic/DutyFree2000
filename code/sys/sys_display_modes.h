// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary
/** The window sizes of this game and the value the Resolution option holds. The sizes a player
 *  can pick come from the modes of the monitor. */
#pragma once
#include "sys_public.h"
#include <algorithm>

namespace dfs::sys {
/** The width of the largest automatic window, in pixels. */
inline constexpr int kWidth720Pixels = 1280;
/** The width of the assumed output, in pixels. */
inline constexpr int kWidth1080Pixels = 1920;
/** The height of the assumed output, in pixels. */
inline constexpr int kHeight1080Pixels = 1080;
/** The height the automatic window never grows past, in pixels. */
inline constexpr int kAutomaticLimitHeightPixels = 896;
/** The largest window the automatic mode opens, in pixels. */
inline constexpr Size kAutomaticWindowLimit{kWidth720Pixels, kAutomaticLimitHeightPixels};
/** How many times the frame size the automatic window starts at. */
inline constexpr int kAutomaticWindowFactor = 2;
/** The vertical field of view the game draws with when none is asked for, in degrees. */
inline constexpr float kDefaultFovDegrees = 60.0f;
/** The output assumed for the view request until a window size is known. */
inline constexpr Size kAssumedOutput{kWidth1080Pixels, kHeight1080Pixels};

/** The Resolution value that follows the frame size. */
inline constexpr int kResolutionAuto = 0;
/** The bits of a Resolution value that hold the height, under the width. */
inline constexpr int kResolutionHeightBits = 16;
/** The widest and tallest window a Resolution value holds, in pixels. */
inline constexpr int kResolutionWidthMax = 0x7FFF, kResolutionHeightMax = 0xFFFF;

/** The Resolution value of a window size. Values rise by width and then by height. */
inline constexpr int resolution_value(Size size) {
    return (size.w << kResolutionHeightBits) | size.h;
}
/** The window size of a Resolution value. */
inline constexpr Size resolution_size(int value) {
    return {value >> kResolutionHeightBits, value & kResolutionHeightMax};
}
/** Picks the window size of a Resolution value, with the automatic size for Auto. */
inline Size display_mode_size(int value, Size automatic) {
    return value == kResolutionAuto ? automatic : resolution_size(value);
}
/** Sizes the first window from the first frame so a small frame opens at a usable size. */
inline Size automatic_window_size(Size frame) {
    return {std::min(kAutomaticWindowLimit.w, frame.w * kAutomaticWindowFactor),
            std::min(kAutomaticWindowLimit.h, frame.h * kAutomaticWindowFactor)};
}
} // namespace dfs::sys
