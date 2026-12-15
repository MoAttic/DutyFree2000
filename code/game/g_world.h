// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_stats.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t resources[5];
    float min[3], max[3];
} WorldRoom;
typedef struct {
    int32_t level, left, top, right, bottom;
} RoomView;
int dfs_visible(const RoomView *view);
int dfs_anyVisible(const RoomView *views, const int32_t *mask, int count);
int dfs_roomIntersections(const WorldRoom *rooms, int count, const float *min, const float *max,
                          int32_t *mask);
void dfs_wind(float *wind, const float *pos, const float *weather, const float *sine);
float dfs_strength(const float *wind, const float *dir);
void dfs_decalStyle(uint32_t type, uint32_t *tex, float *scale, uint32_t *color, int paint,
                    uint64_t *seed, uint32_t *count);
void dfs_unlinkBullet(BulletLinks *node, BulletLinks *prev, BulletLinks *next, int32_t *head,
                      int32_t *tail);
int dfs_rank(int mode, int challenge, int active);
int dfs_storyPreset(int level);
int dfs_hasCombo(const int32_t *combos, int32_t combo);
int dfs_mapTune(uint16_t tune, uint16_t lock);
#ifdef __cplusplus
}
#endif
