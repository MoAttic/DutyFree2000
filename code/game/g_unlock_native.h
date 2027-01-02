// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/unlock.c. */
struct UnlockUnit : GuestCall {
    void chrPlayable();
    void challengeModeAvail();
};
