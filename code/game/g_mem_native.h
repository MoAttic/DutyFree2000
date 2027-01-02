// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of mem/mem.c. */
struct MemUnit : GuestCall {
    void memGetFreeLevel();
    void memGetFreeEter();
    void memMark();
    void memCheck();
    void memLocalFree();
    void memEnd();
    void memMake();
    void memReset();
    void memAlloc();
    void memAllocAlign64();
    void memFree();
};
