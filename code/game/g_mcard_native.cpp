// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_mcard_native.h"
extern "C" {
#include "g_session.h"
}

namespace {
/** Record offsets, sizes and limits of mcard/mcard.c. */
constexpr int kCardRequestEntrySpace = 8;
constexpr int kCardRequestFormat = 6;
constexpr int kMemcardFileHeaderBytes = 8;

/** Starts a memory card request and clears its result. */
void cardRequest(GuestCall &c, uint32_t state) {
    c.slot(c.globals.mcardstate) = state;
    c.slot(c.globals.mcardresult) = 0;
}
} // namespace

/** Returns the clusters the icon files need. */
void McardUnit::mcardIconClusters() {
    result(
        dfs_iconClusters(word(globals.iconfilesize + kWordBytes * arg(0)), globals.earlyUS != 0));
}

/** Starts a check of the memory cards. */
void McardUnit::mcardCheckCards() {
    slot(globals.checkcards_cards_array) = arg(0);
    slot(globals.checkcards_free_array) = arg(1);
    slot(globals.checkcards_state_array) = arg(2);
    cardRequest(*this, 1);
}

/** Selects the port and slot of a memory card. */
void McardUnit::mcardSelectCard() {
    slot(globals.port) = arg(0);
    slot(globals.slot) = arg(1);
}

/** Starts a format of the memory card. */
void McardUnit::mcardFormat() {
    cardRequest(*this, kCardRequestFormat);
}

/** Starts a query of the free entries and space of a memory card. */
void McardUnit::mcardGetEntSpace() {
    slot(globals.getentspace_path) = arg(0);
    slot(globals.getentspace_retval) = arg(1);
    cardRequest(*this, kCardRequestEntrySpace);
}

/** Returns the result of the last memory card request. */
void McardUnit::mcardGetResult() {
    result(word(globals.mcardresult));
}

/** Returns the size of a memory card file with its header. */
void McardUnit::memcardFileSize() {
    result(arg(0) + kMemcardFileHeaderBytes);
}
