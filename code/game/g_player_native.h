// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of player/player.c. */
struct PlayerUnit : GuestCall {
    void playerTick();
    void playerSetStartPos();
};
