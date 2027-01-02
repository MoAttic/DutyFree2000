// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_mm_dialogs_native.h"
extern "C" {
#include "g_system.h"
}
#include <algorithm>

namespace {
/** Record offsets, sizes and limits of mapmaker/mm_dialogs.c. */
constexpr int kCursorBytes = 12;
constexpr int kCursorStackLimit = 10;
constexpr int kDefaultCursorType = 16;
constexpr int kFrontMouseOffset = 32;
constexpr int kHalfWordBits = 16;
constexpr int kZoomDestCount = 3;
constexpr int kLightColorMask = 15;

/** Saves the cursor of the current page and restores the one of the page it moves to. */
void changeCursor(GuestCall &c, int delta) {
    auto &pos = c.slot(c.globals.cursorstackpos);
    const bool past_end = delta > 0 && int32_t(pos) >= kCursorStackLimit;
    const bool past_start = delta < 0 && int32_t(pos) <= 0;
    if (past_end || past_start) {
        return;
    }
    auto mouse = c.memory<int32_t>(c.word(c.globals.front) + kFrontMouseOffset, 2);
    auto &type = *c.memory<int32_t>(c.globals.mmcursor);
    *c.memory<Cursor>(c.globals.cursorstack + kCursorBytes * pos) = {type, mouse[0], mouse[1]};
    pos += static_cast<uint32_t>(delta);
    if (pos < kCursorStackLimit) {
        auto saved = c.memory<Cursor>(c.globals.cursorstack + kCursorBytes * pos);
        type = saved->type;
        mouse[0] = saved->x;
        mouse[1] = saved->y;
    }
}
} // namespace

/** Resets the cursor stack to the centre of the screen. */
void MmDialogsUnit::mmResetCursorPos() {
    auto mouse = memory<int32_t>(word(globals.front) + kFrontMouseOffset, 2);
    for (uint32_t i = 0; i < 2; i++) {
        mouse[i] = int32_t(word(globals.w_w + i * kWordBytes) << kHalfWordBits) >> 1;
    }
    std::fill_n(memory<Cursor>(globals.cursorstack, kCursorStackLimit), kCursorStackLimit,
                Cursor{kDefaultCursorType, mouse[0], mouse[1]});
}

/** Saves the cursor and moves one level up the cursor stack. */
void MmDialogsUnit::mmPushCursorPos() {
    changeCursor(*this, 1);
}

/** Moves one level down the cursor stack and restores the cursor. */
void MmDialogsUnit::mmPopCursorPos() {
    changeCursor(*this, -1);
}

/** Starts a tile zoom window and applies the screen height. */
void MmDialogsUnit::zoomtileWindow() {
    auto z = memory<Zoom>(globals.zoomtilewcx);
    *z = {int(arg(0)), int(arg(1)), int(arg(2)), 0, 0};
    dfs_zoom(z, static_cast<int>(globals.screenHeight));
}

/** Stores the destination of the tile zoom window. */
void MmDialogsUnit::zoomtileWindowDest() {
    slot(globals.zoomdestframes) = arg(kArg3);
    for (int i = 0; i < kZoomDestCount; i++) {
        slot(globals.zoomtiledest + kWordBytes * static_cast<uint32_t>(i)) = arg(i);
    }
}

/** Advances the tile zoom window by one frame. */
void MmDialogsUnit::zoomtileWindowTick() {
    dfs_zoomTick(memory<Zoom>(globals.zoomtilewcx),
                 memory<int32_t>(globals.zoomtiledest, kZoomDestCount),
                 static_cast<int>(globals.screenHeight));
}

/** Returns the distance that matches the size of a tile. */
void MmDialogsUnit::zoomtileSizeToDist() {
    auto tile = memory<int32_t>(word(globals.tiles + kWordBytes * arg(0)), 2);
    ctx->f[0] = dfs_tileDistance(tile[0], tile[1]);
}

/** Stores the colour of the current dialog light. */
void MmDialogsUnit::mmDialogsSetCurLightCol() {
    *memory<uint32_t>(globals.custompalette +
                      kWordBytes * (word(globals.curlightcol) & kLightColorMask)) = arg(0);
}

/** Returns the colour of the current dialog light. */
void MmDialogsUnit::mmDialogsGetCurLightColRGB() {
    result(
        word(globals.custompalette + kWordBytes * (word(globals.curlightcol) & kLightColorMask)));
}

/** Tells whether the tile zoom has finished. */
void MmDialogsUnit::zoomtileZoomed() {
    result(word(globals.zoomdestframes) == 0);
}
