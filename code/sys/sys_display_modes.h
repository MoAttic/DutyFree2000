// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary
/** The named display modes of the Resolution option. The sizes here are the game's own window
 *  choices, so they live in one declared boundary file and nowhere else. */
#pragma once
#include "sys_public.h"
#include <algorithm>

namespace dfs::sys {
/** One entry of the Resolution option: its menu name and the window it asks for. */
struct DisplayMode {
    const char *name; /**< Label shown in the options menu. */
    Size size;        /**< Window size in pixels, zero for the host's own choice. */
};
/** The Resolution option rows in menu order. Row zero follows the frame size. */
inline constexpr DisplayMode kDisplayModes[] = {
    {"Auto", {0, 0}},
    {"640 by 480", {640, 480}},
    {"1280 by 720", {1280, 720}},
    {"1920 by 1080", {1920, 1080}},
};
/** How many rows the Resolution option has. */
inline constexpr int kDisplayModeCount = int(sizeof kDisplayModes / sizeof kDisplayModes[0]);
/** The largest window the automatic mode opens, in pixels. */
inline constexpr Size kAutomaticWindowLimit{1280, 896};
/** How many times the frame size the automatic window starts at. */
inline constexpr int kAutomaticWindowFactor = 2;
/** The vertical field of view the game draws with when none is asked for, in degrees. */
inline constexpr float kDefaultFovDegrees = 60.0f;
/** The output assumed for the view request until a window size is known. */
inline constexpr Size kAssumedOutput{1920, 1080};

/** Picks the window size of a Resolution row, with the automatic size standing in for row zero. */
inline Size display_mode_size(int index, Size automatic) {
    const int row = std::clamp(index, 0, kDisplayModeCount - 1);
    return row == 0 ? automatic : kDisplayModes[row].size;
}
/** Sizes the first window from the first frame so a small frame opens at a usable size. */
inline Size automatic_window_size(Size frame) {
    return {std::min(kAutomaticWindowLimit.w, frame.w * kAutomaticWindowFactor),
            std::min(kAutomaticWindowLimit.h, frame.h * kAutomaticWindowFactor)};
}
} // namespace dfs::sys
