// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/stats.c. */
struct StatsUnit : GuestCall {
    void StatsGetGun();
    void StatsGetChar();
    void StatsSetGun();
    void StatsSetChar();
    void StatsResetStruct();
    void StatsReset();
    void StatsRestart();
    void StatsSet();
    void StatsAdd();
    void StatsGet();
    void StatsBodyPartHit();
    void StatsKillMade();
    void StatsTick();
    void StatsLifeReset();
    void StatsGetAward();
    void StatsGetNumAwards();
    /** The players that have a row of statistics. */
    int32_t playerLimit() const;
    /** One value of a player, or null for a player without a row. */
    float *stat(uint32_t offset = 0) const;
    /** One value of a gun of a player, or null. */
    float *gunStat() const;
    /** One value of a character of a player, or null. */
    float *charStat() const;
};
