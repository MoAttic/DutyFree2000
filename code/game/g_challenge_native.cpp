// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_challenge_native.h"
extern "C" {
#include "g_actors.h"
}

namespace {
/** Record offsets, sizes and limits of game/challenge.c. */
constexpr int kChallengeBestFlag = 0x10000000;
constexpr int kConditionScoreOffset = 12;
constexpr int kPlayerRecordsOffset = 1400;
constexpr int kRecordBytes = 8;
constexpr int kStatsFrameBytes = 64;
constexpr int kChallengeConditionBytes = 20;
constexpr int kChallengeConditionCountOffset = 20;
constexpr int kChallengeConditionsOffset = 16;
constexpr int kChallengeDefBytes = 64;
constexpr int kConditionScoreFlag = 8;
constexpr int kConditionTimeOffset = 16;
} // namespace

/** Tells whether the challenge score beats the stored best of the player. */
void ChallengeUnit::challengeIsBestScore() {
    auto player = nestedCall(globals.statsGetPlayer, kStatsFrameBytes, {0});
    if (!(param(kParamFlagsIndex) & kChallengeBestFlag)) {
        return result(0);
    }
    auto record = player + kPlayerRecordsOffset + kRecordBytes * param(kParamChallengeIndex);
    if (!word(record)) {
        return result(1);
    }
    result(dfs_bestScore(word(scoreCondition(param(kParamChallengeIndex)) + kConditionScoreOffset),
                         sword(globals.challengescore), sword(record + kWordBytes)));
}

/** Returns the guest address of the challenge definition with a given number. */
void ChallengeUnit::challengeGetSetupNum() {
    result(globals.challengedefs + kChallengeDefBytes * arg(0));
}

/** Returns the current challenge definition. */
void ChallengeUnit::challengeGetSetup() {
    result(current_challenge(*this));
}

/** Returns the score of the current challenge. */
void ChallengeUnit::challengeGetScore() {
    result(word(globals.challengescore));
}

/** Finds the score condition of a challenge, or zero when it has none. */
uint32_t ChallengeUnit::scoreCondition(uint32_t index) const {
    auto def = globals.challengedefs + kChallengeDefBytes * index;
    const uint32_t n = word(def + kChallengeConditionCountOffset);
    auto p = word(def + kChallengeConditionsOffset);
    for (uint32_t i = 0; i < n; ++i, p += kChallengeConditionBytes) {
        if (word(p) & kConditionScoreFlag) {
            return p;
        }
    }
    return 0;
}

/** Returns the score condition of a challenge. */
void ChallengeUnit::challengeGetScoreCondition() {
    result(scoreCondition(arg(0)));
}

/** Returns the frames left before the time condition of the challenge ends. */
void ChallengeUnit::GetChallengeTimeLeft() {
    auto def = current_challenge(*this);
    const uint32_t n = word(def + kChallengeConditionCountOffset);
    auto p = word(def + kChallengeConditionsOffset);
    for (uint32_t i = 0; i < n; ++i, p += kChallengeConditionBytes) {
        if (!word(p + kWordBytes)) {
            return result(word(p + kConditionTimeOffset) - word(globals.gameframe));
        }
    }
    result(0);
}

/** The guest address of the current challenge definition. */
uint32_t current_challenge(const GuestCall &call) {
    return call.globals.challengedefs + call.param(kParamChallengeIndex) * kChallengeDefBytes;
}
