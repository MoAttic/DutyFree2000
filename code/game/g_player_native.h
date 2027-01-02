// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The start of a player record: its number and its part of the screen, both corners inside. */
struct PlayerWindow {
    uint32_t index;
    int32_t left, top, right, bottom;
};
/** How many pixels the frame and the blank of a player reach past its left edge. */
inline constexpr int32_t kFrameReach = 2;

/** The native functions of player/player.c. */
struct PlayerUnit : GuestCall {
    void playerTick();
    void playerSetStartPos();
    void playerSetWindow();
};
