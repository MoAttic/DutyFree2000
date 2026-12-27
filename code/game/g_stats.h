// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_state.h"
/** The sizes of the arrays of the statistics of one life and of the medals of a match. */
enum {
    LifeCounts = 9,
    LifeHits = 4,
    LifeScores = 3,
    LifeWeapons = 34,
    LifeMedals = 48,
    MedalSlots = 3
};

/** The statistics of one life, as the guest lays them out. */
typedef struct {
    int32_t counts[LifeCounts];
    float hits[LifeHits];
    int32_t scores[LifeScores], uses[LifeWeapons];
    float duration[LifeWeapons];
    int32_t special, reserved;
    float distance;
    uint8_t medals[LifeMedals];
} LifeStats;

float dfs_matchTime(int32_t frames, float period);
void dfs_lifeReset(LifeStats *life);
int dfs_awardCount(const int32_t *awards);
