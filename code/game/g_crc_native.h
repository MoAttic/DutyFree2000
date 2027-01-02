// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of util/crc.c. */
struct CrcUnit : GuestCall {
    void crcCalc();
    void crcCheck();
    /** The checksum table of the guest. */
    uint32_t *table() const;
};
