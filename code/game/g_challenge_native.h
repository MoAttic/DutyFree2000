// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/challenge.c. */
struct ChallengeUnit : GuestCall {
    void challengeIsBestScore();
    void challengeGetSetupNum();
    void challengeGetSetup();
    void challengeGetScore();
    void challengeGetScoreCondition();
    void GetChallengeTimeLeft();
    /** Finds the score condition of a challenge, or zero when it has none. */
    uint32_t scoreCondition(uint32_t index) const;
};

/** The guest address of the current challenge definition. */
uint32_t current_challenge(const GuestCall &call);
