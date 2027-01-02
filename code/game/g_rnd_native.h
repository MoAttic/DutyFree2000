// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/rnd.c. */
struct RndUnit : GuestCall {
    void newrndseed();
    void newrnd2();
    void newrnd();
};
