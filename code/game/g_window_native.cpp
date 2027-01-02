// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_window_native.h"
extern "C" {
#include "g_system.h"
}
#include <utility>

namespace {
/** Record offsets, sizes and limits of window/window.c. */
constexpr int kScreenHalfWidth = 320;
constexpr int kScreenLastX = 639;
constexpr int kScreenWidth = 640;

/** Returns the window state record of the guest. */
GameWindow &windowState(GuestCall &c) {
    return *c.memory<GameWindow>(c.globals.window);
}
} // namespace

/** Builds the window split table for the current screen height. */
void WindowUnit::windowMake() {
    auto &w = windowState(*this);
    const auto h = static_cast<int>(globals.screenHeight);
    w.sx = {0, kScreenLastX, kScreenHalfWidth, kScreenWidth, kScreenHalfWidth};
    w.sy = {0, h - 1, h / 2, h, h / 2};
}

/** Resets the window state through the restart routine. */
void WindowUnit::windowReset() {
    nestedCall(globals.windowRestart, 0, {});
}

/** Saves the window state for a later switch. */
void WindowUnit::windowSave() {
    *memory<GameWindow>(globals.windowsave) = windowState(*this);
}

/** Swaps the current window state with the saved one. */
void WindowUnit::windowSwitch() {
    std::swap(*memory<GameWindow>(globals.windowsave), windowState(*this));
}
