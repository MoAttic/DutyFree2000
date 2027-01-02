// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of window/window.c. */
struct WindowUnit : GuestCall {
    void windowMake();
    void windowRestart();
    void windowReset();
    void windowEnd() {}
    void windowSet();
    void windowSave();
    void windowSwitch();
    void windowTick() {}
    void windowGfx();
};
