// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { RoomBox, FloorBox, FloorXZ, WallBox } QueryBox;
int dfs_intersects(const SceneBounds *box, const SceneBounds *query, QueryBox kind);
int dfs_insideFloor(const float vertices[][3], unsigned n, const float *pos);
void dfs_modelview(float out[4][4], const float left[4][4], const float right[4][4]);
void dfs_relocateParts(uint32_t parts[][20], int count, uint32_t base);
uint32_t dfs_allowedCheats(const uint32_t defs[][3], uint32_t unlocked, uint32_t mode);
#ifdef __cplusplus
}
#endif
