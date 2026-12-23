// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_math.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** The smallest and largest corner of an axis aligned box. */
typedef struct {
    float min[MathVectorSize], max[MathVectorSize];
} SceneBounds;

/** A wall from a start point to an end point with a height at each end. */
typedef struct {
    float start[MathVectorSize], height, end[MathVectorSize], endHeight;
} SceneWall;

/** A tick count split into hours, minutes, seconds and tenths of a second. */
typedef struct {
    int minutes, seconds, tenths, hours;
} GameTime;

/** The frame to look up, where the animation ends and the keys to search. */
typedef struct {
    float frame, end;
    const int32_t *keys;
    int count;
} KeyFrameQuery;

void dfs_rotateBounds(SceneBounds *box, const float *offset, unsigned rotation);
void dfs_initBounds(SceneBounds *box, float limit);
void dfs_extendBounds(SceneBounds *box, const float *points, unsigned count);
void dfs_wallBounds(SceneBounds *box, const SceneWall *wall);
void dfs_transformWall(SceneWall *wall, float matrix[MathMatrixSize][MathMatrixSize], float height);
void dfs_transformPoints(float *points, unsigned count, unsigned stride,
                         float matrix[MathMatrixSize][MathMatrixSize]);
void dfs_addLights(uint32_t *lights, int32_t *count, uint32_t base, int number);
void dfs_keyFrames(const KeyFrameQuery *query, int *lo, int *hi);
GameTime dfs_gameTime(int ticks, int rate);
#ifdef __cplusplus
}
#endif
