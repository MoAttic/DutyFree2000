// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of em/em.c. */
struct EmUnit : GuestCall {
    void GSBufferWidth();
    void emGetNextPos();
};
