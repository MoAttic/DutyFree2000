// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { StatsStride = 1368, BulletStride = 276 };
typedef struct {
    float values[69], guns[33][5], characters[14][6];
    int32_t streak;
    float times[20];
    int32_t cursor, chain;
    float last;
} PlayerStats;
void dfs_resetStatsRow(PlayerStats *row, float limit);
void dfs_resetStats(PlayerStats *rows, float limit);
typedef struct {
    int32_t next, prev;
} BulletLinks;

int32_t dfs_playerLimit(int32_t mode, uint32_t flags, int32_t players, int32_t active);
typedef struct {
    const float *first;
    int32_t limit;
} StatColumn;
int dfs_statExtreme(StatColumn column, int count, float best, int maximum);
float dfs_statAverage(StatColumn column, int count);
void dfs_timePause(int32_t *paused, int pause);
int dfs_bulletGetGroupType(int32_t type);
int dfs_bulletTypeExplosive(int32_t type);
void dfs_insertBullet(BulletLinks *node, BulletLinks *neighbor, int32_t *end, int32_t index,
                      int head);

#ifdef __cplusplus
}
#endif
