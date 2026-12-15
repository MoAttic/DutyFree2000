// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
float dfs_hittestMoveCircleToPoint(float x, float y, float r, float dx, float dy, float px,
                                   float py, float *norm);
float dfs_hittestMoveCircleToLine(float x, float y, float r, float dx, float dy, float ax, float ay,
                                  float bx, float by, float *norm);
float dfs_hittestMoveCircleToCircle(float x, float y, float radius, float dx, float dy,
                                    float otherX, float otherY, float otherRadius, float *normal);
int dfs_hittestLineBox(float *origin, float *direction, float *min, float *max);
int dfs_hittestLineTri(float *origin, float *dir, float *v0, float *v1, float *v2, float *hit,
                       float *normal);
int dfs_hittestLinePoly(float *origin, float *dir, float verts[][3], unsigned char *indices,
                        int count, float *n, float *hit, float *normal);
int dfs_hittestLineCyl(float *hit, float *normal, float cx, float cy, float cz, float r, float h,
                       float dx, float dy, float dz, float px, float py, float pz);
int dfs_HitTestLineCylinder(const float *origin, const float *dir, const float *p0, const float *p1,
                            float rs, float *intersection, float *normal);
float dfs_HitTestDistanceLineSegmentToLineSegmentSquared(const float p0[3], const float p1[3],
                                                         const float q0[3], const float q1[3],
                                                         float segP0[3], float segP1[3]);
#ifdef __cplusplus
}
#endif
