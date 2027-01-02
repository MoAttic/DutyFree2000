// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_cheats_native.h"
extern "C" {
#include "g_queries.h"
}

namespace {
/** Record offsets, sizes and limits of game/cheats.c. */
constexpr int kCheatDefCount = 15;
constexpr int kCheatDefWordCount = 3;
constexpr int kChrSelectCheatFlags = 8199;
constexpr int kStoryCheatClass = 7;
constexpr int kCheatsBlockedFlags = 0x2020;
} // namespace

/** Returns the cheat flags that unlock character selection. */
void CheatsUnit::cheatsChrSelect() {
    result(kChrSelectCheatFlags);
}

/** Returns the arcade cheats the unlocked set allows. */
void CheatsUnit::cheatsArcade() {
    result(
        dfs_allowedCheats(memory<uint32_t[kCheatDefWordCount]>(globals.cheatdefs, kCheatDefCount),
                          word(globals.unlockedcheats), 0));
}

/** Returns the story cheats the unlocked set allows. */
void CheatsUnit::cheatsStory() {
    result(
        dfs_allowedCheats(memory<uint32_t[kCheatDefWordCount]>(globals.cheatdefs, kCheatDefCount),
                          word(globals.unlockedcheats), kStoryCheatClass));
}

/** Recomputes the allowed cheats from the unlocked set and the game mode. */
void CheatsUnit::cheatsReset() {
    *memory<uint32_t>(globals.allowedcheats) =
        param(kParamFlagsIndex) & kCheatsBlockedFlags
            ? 0
            : dfs_allowedCheats(
                  memory<uint32_t[kCheatDefWordCount]>(globals.cheatdefs, kCheatDefCount),
                  word(globals.unlockedcheats), param(kParamModeIndex));
}

/** The cheats that are allowed, selected and unlocked. */
uint32_t cheats_in_use(const GuestCall &call) {
    return call.word(call.globals.allowedcheats) & call.word(call.globals.selectedcheats) &
           call.word(call.globals.unlockedcheats);
}
