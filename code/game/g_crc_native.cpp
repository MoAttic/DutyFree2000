// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_crc_native.h"
extern "C" {
#include "g_util.h"
}

namespace {
/** Record offsets, sizes and limits of util/crc.c. */
constexpr int kCrcTableEntries = 256;
} // namespace

/** The checksum table of the guest. */
uint32_t *CrcUnit::table() const {
    return memory<uint32_t>(globals.crc_table, kCrcTableEntries);
}

/** Returns the checksum of a block. */
void CrcUnit::crcCalc() {
    result(util_crcCalc(memory<uint8_t>(arg(0), arg(1)), arg(1), table()));
}

/** Tells whether a block has a checksum. */
void CrcUnit::crcCheck() {
    result(util_crcCheck(memory<uint8_t>(arg(0), arg(1)), arg(1), table(), arg(2)));
}
