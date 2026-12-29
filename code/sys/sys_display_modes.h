// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary
/** The window sizes of this game and the value the Resolution option holds. The sizes a player
 *  can pick come from the modes of the monitor. */
#pragma once
#include "sys_public.h"
#include <algorithm>

namespace dfs::sys {
/** The width of the automatic window, in pixels. */
inline constexpr int kWidth720Pixels = 1280;
/** The width of the assumed output, in pixels. */
inline constexpr int kWidth1080Pixels = 1920;
/** The height of the assumed output, in pixels. */
inline constexpr int kHeight1080Pixels = 1080;
/** The height of the automatic window, in pixels. */
inline constexpr int kHeight720Pixels = 720;
/** The window the automatic mode opens, 16 by 9 so the first picture fills it. */
inline constexpr Size kAutomaticWindow{kWidth720Pixels, kHeight720Pixels};
/** The vertical field of view the game draws with when none is asked for, in degrees. */
inline constexpr float kDefaultFovDegrees = 60.0f;
/** The output assumed for the view request until a window size is known. */
inline constexpr Size kAssumedOutput{kWidth1080Pixels, kHeight1080Pixels};

/** The sides of the frame the console draws in a match, in pixels before the Render Scale. */
inline constexpr int kConsoleFrameWidth = 640;
inline constexpr int kConsoleFrameHeight = 448;

/** The Resolution value that keeps the automatic window. */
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
} // namespace dfs::sys
