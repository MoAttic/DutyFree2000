// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of mem/memdb.c. */
struct MemdbUnit : GuestCall {
    void memdbRestart();
    void memdbReset();
    void memdbTick();
    void memdbPrintFree();
    void memdbAlloc();
};

/** Takes memory of the draw list that is being built. */
uint32_t take_draw_memory(GuestCall &call, uint32_t bytes);
