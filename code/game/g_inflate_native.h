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
    void inflateBlock();
    void getHeader();
    void inflateData();
    void fileInflate();
};

/** Inflates a gzip image of some bytes in guest memory into a buffer, which must be large enough,
 *  and tells how many bytes it wrote. */
uint32_t file_inflate(GuestCall &call, uint32_t from, uint32_t bytes, uint32_t to);
