// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_game_native.h"
extern "C" {
#include "g_scene.h"
#include "g_world.h"
}
#include "g_challenge_native.h"
#include "g_text_native.h"

namespace {
/** Record offsets, sizes and limits of game/game.c. */
constexpr int kFormatFrameBytes = 128;
constexpr int kFormatMinutesOffset = 8;
constexpr int kFormatSecondsOffset = 16;
constexpr int kHoursOffsetLocalized = 8;
constexpr int kHoursOffsetPlain = 16;
constexpr int kMinuteDisplayLimit = 100;
constexpr int kMinuteDisplayMax = 99;
constexpr int kMinutesPerHour = 60;
constexpr int kNoTimeFormatOffset = 8;
constexpr int kNoTimeTextKey = 440;
constexpr int kSecondsTextKey = 707;
constexpr int kTeamEntryBytes = 8;
constexpr int kTeamGameMode = 4;
constexpr int kTeamNameBytes = 16;
constexpr int kTeamNameFormatKey = 706;
constexpr int kTeamNameKeyBase = 422;
constexpr int kVafmtFrameBytes = 16;
constexpr int kChallengeModeFlag = 32;
constexpr int kChallengeRankOffset = 48;
constexpr int kRankScoreOffset = 16;
} // namespace

/** Tells that the first button code unlocks nothing. */
void GameUnit::UnlockCombo() {
    result(0);
}

/** Tells that the second button code unlocks nothing. */
void GameUnit::UnlockCombo2() {
    result(0);
}

/** Returns the display name of a team for the current game mode. */
void GameUnit::gameGetTeamName() {
    auto team = arg(0);
    const bool has_team = team == 1 || team == 2;
    if (param(kParamModeIndex) == kTeamGameMode && has_team) {
        result(globals.languages ? language_text(*this, kTeamNameKeyBase + team)
                                 : globals.firstTeam + kTeamNameBytes * (team - 1));
        return;
    }
    auto entry = globals.teamdata - kTeamEntryBytes + kTeamEntryBytes * team;
    if (globals.languages) {
        result(nestedCall(globals.vafmt, kVafmtFrameBytes,
                          {globals.teamFormat, language_text(*this, kTeamNameFormatKey),
                           language_text(*this, static_cast<uint32_t>(*memory<int16_t>(entry)))}));
    } else {
        result(nestedCall(globals.vafmt, kVafmtFrameBytes, {globals.teamFormat, word(entry)}));
    }
}

/** Formats a time for the bag tag display. */
void GameUnit::gameFormatBagTagTime() {
    if (!arg(0)) {
        return result(globals.languages ? language_text(*this, kNoTimeTextKey)
                                        : globals.teamFormat + kNoTimeFormatOffset);
    }
    auto t = dfs_gameTime(sarg(0), static_cast<int>(globals.frameRate));
    result(nestedCall(globals.vafmt, kVafmtFrameBytes,
                      {globals.bagFormat,
                       uint32_t(t.minutes >= kMinuteDisplayLimit ? kMinuteDisplayMax : t.minutes),
                       uint32_t(t.seconds), uint32_t(t.tenths)}));
}

/** Formats a game time as hours, minutes and seconds into the shared time string. */
void GameUnit::gameFormatTime() {
    if (!arg(0)) {
        return result(globals.languages ? language_text(*this, kNoTimeTextKey)
                                        : globals.teamFormat + kNoTimeFormatOffset);
    }
    auto t = dfs_gameTime(sarg(0), static_cast<int>(globals.frameRate));
    auto out = globals.timeString;
    *memory<char>(out) = 0;
    auto append = [&](std::initializer_list<uint32_t> args) {
        auto part = nestedCall(globals.vafmt, kFormatFrameBytes, args);
        nestedCall(globals.concat, kFormatFrameBytes, {out, part});
    };
    auto hours =
        globals.teamFormat + (globals.languages ? kHoursOffsetLocalized : kHoursOffsetPlain);
    if (t.hours > 0) {
        append({hours, uint32_t(t.hours)});
    }
    if (t.hours || t.minutes > 0) {
        append({hours + kFormatMinutesOffset, uint32_t(t.minutes % kMinutesPerHour)});
    }
    if (globals.languages) {
        append({hours + kFormatSecondsOffset, uint32_t(t.seconds), uint32_t(t.tenths),
                language_text(*this, kSecondsTextKey)});
    } else {
        append({globals.bagFormat + kFormatSecondsOffset, uint32_t(t.seconds), uint32_t(t.tenths)});
    }
    result(out);
}

/** Returns the rank shown for the current game mode. */
void GameUnit::gameModeDisplayRank() {
    int rank = dfs_rank(sparam(kParamModeIndex), sparam(kParamChallengeIndex),
                        sparam(kParamFlagsIndex) & kChallengeModeFlag);
    result(rank < 0 ? sword(word(current_challenge(*this) + kChallengeRankOffset) +
                            kRankScoreOffset) >= 0
                    : rank);
}
