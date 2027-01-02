// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of timer/timers.c. */
struct TimersUnit : GuestCall {
    void timerRestart();
    void timerReset();
    void timerNew();
    void timerTick();
    void timerEnd() {}
    void timerRelease();
};
