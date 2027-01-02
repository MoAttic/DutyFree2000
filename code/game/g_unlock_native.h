// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/unlock.c, which are all of them. */
struct UnlockUnit : GuestCall {
    void chrPlayable();
    void chrAvail();
    void levelAvailSTORY();
    void levelAvail();
    void botsetAvail();
    void challengeModeAvail();
    void challengeAvail();
    void unlockedset();
    void unlockedEx();
};
