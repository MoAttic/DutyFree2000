// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/misc.c. */
struct MiscUnit : GuestCall {
    void vafmt();
    void PowerOf2();
    void bubbleSort();
};
