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
    void memRestart() {}
    void memReset();
    void memAlloc();
    void memAllocAlign64();
    void memFree();
    void memPrintFree() {}
};

/** The arenas that a block of guest memory can come from, by their numbers in the game. */
enum class Arenas : uint32_t { Local = 0, Level = 1, Eternal = 2 };

/** Takes guest memory of an arena. Ends the run when the arena is full, as the game does. */
uint32_t take_memory(GuestCall &call, uint32_t bytes, Arenas kind);
