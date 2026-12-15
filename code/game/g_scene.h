// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float min[3], max[3];
} SceneBounds;
typedef struct {
    float start[3], height, end[3], endHeight;
} SceneWall;
typedef struct {
    int minutes, seconds, tenths, hours;
} GameTime;

void dfs_rotateBounds(SceneBounds *box, const float *offset, unsigned rotation);
void dfs_initBounds(SceneBounds *box, float limit);
void dfs_extendBounds(SceneBounds *box, const float *points, unsigned count);
void dfs_wallBounds(SceneBounds *box, const SceneWall *wall);
void dfs_transformWall(SceneWall *wall, float matrix[4][4], float height);
void dfs_transformPoints(float *points, unsigned count, unsigned stride, float matrix[4][4]);
void dfs_addLights(uint32_t *lights, int32_t *count, uint32_t base, int number);
void dfs_keyFrames(float frame, float end, const int32_t *keys, int count, int *lo, int *hi);
GameTime dfs_gameTime(int ticks, int rate);
#ifdef __cplusplus
}
#endif
