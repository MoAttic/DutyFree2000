// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/cheats.c. */
struct CheatsUnit : GuestCall {
    void cheatsChrSelect();
    void cheatsArcade();
    void cheatsStory();
    void cheatsReset();
};

/** The cheats that are allowed, selected and unlocked. */
uint32_t cheats_in_use(const GuestCall &call);
