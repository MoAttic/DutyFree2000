// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/timer.c. */
struct TimerUnit : GuestCall {
    void timeGet();
    void timeTickStart();
    void timeTickEnd();
    void timePause();
    void timeGetPause();
    void timeMake();
    void timeTickRetrace();
};
