// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_window_native.h"
#include "g_ee_float.h"
#include "g_memdb_native.h"
extern "C" {
#include "g_system.h"
}
#include <array>
#include <utility>

namespace {
/** Record offsets, sizes and limits of window/window.c. */
constexpr int kScreenHalfWidth = 320;
constexpr int kScreenLastX = 639;
constexpr int kScreenWidth = 640;
/** From this many local players on, each has a part of the screen. */
constexpr int kSplitPlayers = 2;

/** The packet that sets the view of the VU1: the VIF unpack of four quadwords, their values and the
 *  start of the program that reads them. */
constexpr uint32_t kViewUnpack = 0x6c048010, kViewStart = 0x1400078b;
constexpr uint32_t kViewWords = 20, kQuadWords = 4, kCallTagKind = 48;
/** The DMA tag of a packet: its quadwords, its kind, its address and the tag after it. */
constexpr uint32_t kTagKindByte = 3, kTagAddress = 4, kTagBytes = 16;
/** The middle of the GS in pixels, and the top edge that centres a screen of 224 or 256 lines. */
constexpr float kGsCentre = 2048.0f, kGsLeft = 1728.0f;
constexpr EeFloat kViewDepth = 32768.0f, kViewNear = -32767.0f;

/** Returns the window state record of the guest. */
GameWindow &windowState(GuestCall &c) {
    return *c.memory<GameWindow>(c.globals.window);
}

/** The size of a part of the screen as a share of the whole. */
float share(int32_t part, int32_t whole) {
    return (EeFloat::of(part) / EeFloat::of(whole)).host();
}

/** One axis of a window between two pixels, both inside it. */
Axis axis_between(int32_t lo, int32_t hi) {
    const int32_t size = hi - lo + 1;
    return {lo, hi, (lo + hi + 1) >> 1, size, size >> 1};
}
} // namespace

/** Builds the window split table for the current screen height. */
void WindowUnit::windowMake() {
    auto &w = windowState(*this);
    const auto h = static_cast<int>(globals.screenHeight);
    w.sx = {0, kScreenLastX, kScreenHalfWidth, kScreenWidth, kScreenHalfWidth};
    w.sy = {0, h - 1, h / 2, h, h / 2};
}

/** Opens the window to the whole screen. */
void WindowUnit::windowRestart() {
    auto &w = windowState(*this);
    w.x = w.sx;
    w.y = w.sy;
    w.scaleX = share(w.sx.size, w.sx.size);
    w.scaleY = share(w.sy.size, w.sy.size);
    w.wideX = w.wideY = 0;
}

/** Opens the window to the whole screen for a new level. */
void WindowUnit::windowReset() {
    windowRestart();
}

/** Sets the window to the pixels between two corners, both inside it. */
void WindowUnit::windowSet() {
    auto &w = windowState(*this);
    w.x = axis_between(sarg(0), sarg(2));
    w.y = axis_between(sarg(1), sarg(kArg3));
    w.scaleX = share(w.x.size, w.sx.size);
    w.scaleY = share(w.y.size, w.sy.size);
    w.wideX = w.wideY = sword(globals.local_count) >= kSplitPlayers;
}

/** Appends the packet to the draw list that gives the VU1 the size and the centre of the window. */
void WindowUnit::windowGfx() {
    const auto &w = windowState(*this);
    const EeFloat zero = 0.0f, one = 1.0f;
    const EeFloat top = kGsCentre - static_cast<float>(globals.screenHeight) / 2;
    const std::array<EeFloat, kViewWords> packet = {
        EeFloat::raw(kViewUnpack),
        EeFloat::of(w.x.half),
        EeFloat::of(-w.y.half),
        kViewNear,
        one,
        EeFloat(kGsLeft) + EeFloat::of(w.x.lo) + EeFloat::of(w.x.half),
        top + EeFloat::of(w.y.lo) + EeFloat::of(w.y.half),
        kViewDepth,
        zero,
        one,
        one,
        one,
        one,
        one,
        one,
        one,
        one,
        EeFloat::raw(kViewStart),
        zero,
        zero};
    const uint32_t at = take_draw_memory(*this, sizeof packet);
    std::memcpy(memory<EeFloat>(at, kViewWords), packet.data(), sizeof packet);
    const uint32_t tag = word(globals.gfxtag);
    *memory<uint16_t>(tag) = kViewWords / kQuadWords;
    *memory<uint8_t>(tag + kTagKindByte) = kCallTagKind;
    slot(tag + kTagAddress) = at;
    slot(globals.gfxtag) = tag + kTagBytes;
}

/** Saves the window state for a later switch. */
void WindowUnit::windowSave() {
    *memory<GameWindow>(globals.windowsave) = windowState(*this);
}

/** Swaps the current window state with the saved one. */
void WindowUnit::windowSwitch() {
    std::swap(*memory<GameWindow>(globals.windowsave), windowState(*this));
}
