// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_state.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t counts[9];
    float hits[4];
    int32_t scores[3], uses[34];
    float duration[34];
    int32_t special, reserved;
    float distance;
    uint8_t medals[48];
} LifeStats;

typedef struct {
    PlayerStats *rows;
    int players, participants, mode;
    uint32_t flags;
    float elapsed, limit;
    int32_t (*medals)[3];
    uint32_t (*awards)[3];
    uint64_t *seed;
    uint32_t *count;
    void *guest;
    int (*weight)(void *, int);
    int (*rank)(void *, int);
    uint32_t (*name)(void *, int);
} MedalMatch;
void dfs_calcMedals(const MedalMatch *match);

float dfs_matchTime(int32_t frames, float period);
void dfs_lifeReset(LifeStats *life);
void dfs_lifeCombine(LifeStats *out, const LifeStats *a, const LifeStats *b, const LifeStats *c);
void dfs_lifeAdd(LifeStats *life, const PlayerStats *row, int32_t frames, const int32_t *medals);
void dfs_calculateStats(PlayerStats *row, float seconds);
void dfs_kill(PlayerStats *from, PlayerStats *to, float *deaths, float *kills, float *gun,
              int special, int suicide, float time);
void dfs_bodyHit(PlayerStats *from, PlayerStats *to, uint32_t part);
int dfs_awardCount(const int32_t *awards);

#ifdef __cplusplus
}
#endif
