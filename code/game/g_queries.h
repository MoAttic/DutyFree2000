// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_math.h"
#include "g_scene.h"
#ifdef __cplusplus
extern "C" {
#endif

/** The number of words of a part record, of a cheat definition and of a floor vertex. */
enum { QueryPartWords = 20, QueryCheatWords = 3, QueryVertexWords = 3 };

/** The kind of box test an intersection query makes. */
typedef enum { RoomBox, FloorBox, FloorXZ, WallBox } QueryBox;
int dfs_intersects(const SceneBounds *box, const SceneBounds *query, QueryBox kind);
int dfs_insideFloor(const float vertices[][QueryVertexWords], unsigned n, const float *pos);
void dfs_modelview(float out[MathMatrixSize][MathMatrixSize],
                   const float left[MathMatrixSize][MathMatrixSize],
                   const float right[MathMatrixSize][MathMatrixSize]);
void dfs_relocateParts(uint32_t parts[][QueryPartWords], int count, uint32_t base);
uint32_t dfs_allowedCheats(const uint32_t defs[][QueryCheatWords], uint32_t unlocked,
                           uint32_t mode);
#ifdef __cplusplus
}
#endif
