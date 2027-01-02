// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_unlock_native.h"

namespace {
/** Record offsets, sizes and limits of game/unlock.c. */
constexpr int kSmallFrameBytes = 16;
constexpr int kUnlockDefBytes = 16;
} // namespace

/** Tells whether a character is playable or unlocked. */
void UnlockUnit::chrPlayable() {
    auto def = globals.unlock_playable_chrs + kUnlockDefBytes * arg(0);
    result(word(def) && *memory<uint8_t>(globals.pcarray + 1)
               ? 1
               : nestedCall(globals.unlockedEx, kSmallFrameBytes, {def, 0}));
}

/** Tells whether challenge mode is unlocked. */
void UnlockUnit::challengeModeAvail() {
    result(nestedCall(globals.unlockedEx, kSmallFrameBytes, {globals.unlock_challengemode, 0}));
}
