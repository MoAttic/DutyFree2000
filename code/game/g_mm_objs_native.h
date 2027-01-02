// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of mapmaker/mm_objs.c. */
struct MmObjsUnit : GuestCall {
    void debugitems();
    void mmAllocItem();
};
