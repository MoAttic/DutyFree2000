// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/profile.c. The game never times anything with them, so its nine
 *  functions for that have no caller and no native form. */
struct ProfileUnit : GuestCall {
    void profileMake() {}
    void profileRestart();
    void profileReset();
    void profileTick();
    void profileGfx() {}
    void profileEnd() {}
};
