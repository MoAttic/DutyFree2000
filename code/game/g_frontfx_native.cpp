// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_frontfx_native.h"
#include "g_public.h"
#include "sys/sys_clouds.h"
#include <mutex>
#include <optional>
#include <utility>

namespace {
/** The clock and the two scroll pairs of the front end lie one after the other from frontbgtime. */
constexpr uint32_t kWaveFloats = 5;
constexpr uint32_t kWaveClockIndex = 0, kLowerScrollXIndex = 1, kLowerScrollYIndex = 2,
                   kUpperScrollXIndex = 3, kUpperScrollYIndex = 4;

/** The wave phase of the last wallpaper drawn, until the host takes it. */
std::mutex g_wallpaper_lock;

std::optional<dfs::sys::CloudPhase> g_wallpaper;
} // namespace

std::optional<dfs::sys::CloudPhase> game_take_menu_wallpaper() {
    const std::lock_guard guard(g_wallpaper_lock);
    return std::exchange(g_wallpaper, std::nullopt);
}

/** Notes where the waves stand, so the host can draw the same two cloud layers past the edges of
 *  the console picture, and lets the game draw its own. */
void FrontFxUnit::frontfxBgGfx() {
    const float *wave = memory<float>(globals.frontbgtime, kWaveFloats);
    {
        const std::lock_guard guard(g_wallpaper_lock);
        g_wallpaper =
            dfs::sys::CloudPhase{wave[kWaveClockIndex],    wave[kLowerScrollXIndex],
                                 wave[kLowerScrollYIndex], wave[kUpperScrollXIndex],
                                 wave[kUpperScrollYIndex], static_cast<int>(globals.screenHeight)};
    }
    runBody();
}
