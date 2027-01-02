// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_chr_native.h"
extern "C" {
#include "g_actors.h"
}
#include "g_cheats_native.h"

namespace {
/** Record offsets, sizes and limits of chr/chr.c. */
constexpr int kScoreFlagTrackLosses = 16;
constexpr int kScoreModeMax = 7;
constexpr int kScoreModeTeams = 3;
constexpr uint32_t kActorScoreBytes = sizeof(ActorScore);

/** Aborts with an address error when an actor id is outside the loss table. */
void checkLossIndex(GuestCall &c, uint32_t id) {
    if (id >= sizeof(ActorScore::losses) / sizeof(int16_t)) {
        c.runtime->SignalException(c.ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
}

/** Builds the score board over the local and active characters of the running match. */
ScoreBoard scores(GuestCall &c) {
    const auto count =
        static_cast<int32_t>(c.word(c.globals.local_count) + c.word(c.globals.active_chars));
    if (count > 0) {
        checkLossIndex(c, static_cast<uint32_t>(count - 1));
    }
    return {c.memory<ActorScore>(c.word(c.globals.chrinfo),
                                 count > 0 ? static_cast<uint32_t>(count) : 0u),
            count, c.param(kParamModeIndex), c.param(kParamFlagsIndex)};
}
} // namespace

/** Commits the possible hit part as the last hit part. */
void ChrUnit::chrConfirmLastHitPart() {
    *memory<uint32_t>(globals.lastHit) = word(globals.possibleHit);
}

/** Returns the last hit part of the character. */
void ChrUnit::chrGetLastHitPart() {
    result(word(globals.lastHit));
}

/** Stores the argument as the last hit part of the character. */
void ChrUnit::chrSetLastHitPart() {
    *memory<uint32_t>(globals.lastHit) = arg(0);
}

/** Counts the kills of one actor on the score board. */
void ChrUnit::chrCountKills() {
    auto board = scores(*this);
    auto actor = memory<ActorScore>(arg(0));
    if (board.flags & kScoreFlagTrackLosses) {
        checkLossIndex(*this, static_cast<uint32_t>(actor->id));
    }
    result(dfs_kills(board, actor));
}

/** Counts the losses of one actor on the score board. */
void ChrUnit::chrCountLosses() {
    auto id = word(arg(0));
    checkLossIndex(*this, id);
    result(dfs_losses(scores(*this), static_cast<int>(id)));
}

/** Returns the score of one team from the score board. */
void ChrUnit::teamGetScore() {
    auto board = scores(*this);
    if (board.mode == kScoreModeTeams && (board.flags & kScoreFlagTrackLosses)) {
        for (int i = 0; i < board.count; ++i) {
            if (board.rows[i].team == int32_t(arg(0))) {
                checkLossIndex(*this, static_cast<uint32_t>(board.rows[i].id));
            }
        }
    }
    result(dfs_teamScore(board, sarg(0)));
}

/** Returns the score of one character for the current game mode. */
void ChrUnit::chrGetScore() {
    auto board = scores(*this);
    if (board.mode < 1 || board.mode > kScoreModeMax) {
        return result(0);
    }
    auto actor = memory<ActorScore>(word(globals.chrinfo) + arg(0) * kActorScoreBytes);
    if (board.mode == kScoreModeTeams && (board.flags & kScoreFlagTrackLosses)) {
        checkLossIndex(*this, static_cast<uint32_t>(actor->id));
    }
    result(dfs_score(board, actor));
}

/** Reads the scale of one character from the character table. */
void ChrUnit::chrGetScale() {
    ctx->f[0] = *memory<float>(globals.chrs + globals.scaleStride * (arg(0) + 1) - kWordBytes);
}

/** Returns the head prop a character type uses. */
void ChrUnit::chrGetChrHeadPropUse() {
    result(dfs_headProp(arg(0)));
}

/** Returns the head prop of a character type when the cheats make it visible. */
void ChrUnit::chrGetChrHeadProp() {
    result(dfs_headVisible(arg(1), cheats_in_use(*this)) ? dfs_headProp(arg(0)) : -1);
}
