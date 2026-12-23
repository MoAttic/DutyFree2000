// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_state.h"
#ifdef __cplusplus
extern "C" {
#endif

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

/** The players of a match and the guest routines that rank them for the medals. */
typedef struct {
    PlayerStats *rows;
    int players, participants, mode;
    uint32_t flags;
    float elapsed, limit;
    int32_t (*medals)[MedalSlots];
    uint32_t (*awards)[MedalSlots];
    uint64_t *seed;
    uint32_t *count;
    void *guest;
    int (*weight)(void *, int);
    int (*rank)(void *, int);
    uint32_t (*name)(void *, int);
} MedalMatch;
void dfs_calcMedals(const MedalMatch *match);

/** The two players of a kill and the tallies it adds to. */
typedef struct {
    PlayerStats *from, *to;
    float *deaths, *kills, *gun;
    int special, suicide;
    float time;
} KillEvent;

float dfs_matchTime(int32_t frames, float period);
void dfs_lifeReset(LifeStats *life);
void dfs_lifeCombine(LifeStats *out, const LifeStats *a, const LifeStats *b, const LifeStats *c);
void dfs_lifeAdd(LifeStats *life, const PlayerStats *row, int32_t frames, const int32_t *medals);
void dfs_calculateStats(PlayerStats *row, float seconds);
void dfs_kill(const KillEvent *kill);
void dfs_bodyHit(PlayerStats *from, PlayerStats *to, uint32_t part);
int dfs_awardCount(const int32_t *awards);

#ifdef __cplusplus
}
#endif
