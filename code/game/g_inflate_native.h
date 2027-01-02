// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of file/inflate.c. */
struct InflateUnit : GuestCall {
    void AllocReset();
    void AllocMem();
    void FlushOut();
    void huft_build();
    void inflate_codes();
    void inflate_stored();
    void inflate_fixed();
    void inflate_dynamic();
};
