// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_mcseq_native.h"
extern "C" {
#include "g_session.h"
}
#include "g_guest_loop.h"

namespace {
/** Record offsets, sizes and limits of front/mcseq.c. */
constexpr int kCardCount = 8;
constexpr uint32_t kCardFlagsMask = 6u;
constexpr int kCardLast = 7;
constexpr int kFrontWindowCountOffset = 20;
constexpr int kMcseqPollState = 23;
constexpr int kSmallFrameBytes = 16;
} // namespace

/** Closes the memory card window if it is open. */
void McseqUnit::mcseqWindowClose() {
    auto &opened = *memory<uint8_t>(globals.mcseq_windowopened);
    if (opened) {
        --slot(word(globals.front) + kFrontWindowCountOffset);
    }
    opened = 0;
}

/** Returns the clusters a save needs. */
void McseqUnit::mcseqGetRequiredSpace() {
    result(word(globals.useclusters));
}

/** Returns the result of the memory card sequence. */
void McseqUnit::mcseqGetResult() {
    result(word(globals.mcseq_result));
}

/** Stores the controller the memory card sequence listens to. */
void McseqUnit::mcseqController() {
    slot(globals.mcseq_controller) = arg(0);
}

/** Appends an extra option to the memory card sequence. */
void McseqUnit::mcseqAddOption() {
    auto &count = slot(globals.mcseq_extras);
    slot(globals.mcseq_extra + kWordBytes * count++) = arg(0);
}

/** Advances the memory card poll once a card is selected. */
void McseqUnit::mcseqPollLoop() {
    bool selected = word(globals.mcseq_curcard) != UINT32_MAX;
    slot(globals.mcseq_pollcount) = !selected;
    if (selected) {
        slot(globals.mcseq_state) = kMcseqPollState;
        slot(globals.pollcounter) = globals.frameRate;
    }
}

/** Returns the memory card poll count. */
void McseqUnit::mcseqPollCount() {
    result(word(globals.mcseq_pollcount));
}

/** Marks every memory card as unchecked and clears the current card. */
void McseqUnit::mcseqUnvalidateCards() {
    auto cards = memory<uint32_t>(globals.mcseq_cards, kCardCount);
    for (int i = kCardLast; i >= 0; --i) {
        cards[i] = 1;
        if (i && runtime->eeCheckpointDue()) {
            return;
        }
    }
    slot(globals.mcseq_curcard) = UINT32_MAX;
    slot(globals.mcseq_flags) &= ~kCardFlagsMask;
}

/** Returns the current memory card. */
void McseqUnit::mcseqGetCurCard() {
    result(word(globals.mcseq_curcard));
}

/** Selects a memory card and marks it as checked. */
void McseqUnit::mcseqSetCurCard() {
    slot(globals.mcseq_cards + kWordBytes * arg(0)) = 1;
    slot(globals.mcseq_flags) &= ~kCardFlagsMask;
    slot(globals.mcseq_curcard) = arg(0);
}

/** Counts the memory cards that are present. */
void McseqUnit::mcseqGetNumCards() {
    result(dfs_cardCount(guest_loop(*this), memory<int32_t>(globals.mcseq_cards, kCardCount)));
}

/** Resets the memory card sequence. */
void McseqUnit::mcseqMake() {
    nestedCall(globals.mcseqUnvalidateCards, kSmallFrameBytes, {});
    *memory<uint8_t>(globals.mcseq_windowopened) = 0;
    slot(globals.mcseq_controller) = 0;
    slot(globals.mcseq_extras) = 0;
}
