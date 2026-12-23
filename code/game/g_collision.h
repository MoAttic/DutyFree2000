// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_geometry.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** A point on the floor plane of the circle queries. */
typedef struct {
    float x, y;
} Point2;

/** A circle on the floor plane with its radius. */
typedef struct {
    float x, y, radius;
} Circle2;

/** A circle that moves by one step: its start, its radius and the step it takes. */
typedef struct {
    float x, y, radius, dx, dy;
} CircleSweep;

/** A triangle given by its three corners. */
typedef struct {
    const float *v0, *v1, *v2;
} Triangle3;

/** A convex polygon given by its corner table, its corner order and its plane normal. */
typedef struct {
    const float (*verts)[GeomAxes];
    const unsigned char *indices;
    int count;
    const float *n;
} Polygon3;

/** An upright cylinder given by its base centre, radius and height. */
typedef struct {
    float cx, cy, cz, radius, height;
} Cylinder3;

/** A point moving along a direction, tested against an upright cylinder. */
typedef struct {
    float dx, dy, dz, px, py, pz;
} CylinderSweep;

float dfs_hittestMoveCircleToPoint(const CircleSweep *sweep, const Point2 *point, float *norm);
float dfs_hittestMoveCircleToLine(const CircleSweep *sweep, const Point2 *a, const Point2 *b,
                                  float *norm);
float dfs_hittestMoveCircleToCircle(const CircleSweep *sweep, const Circle2 *other, float *normal);
int dfs_hittestLineBox(float *origin, float *direction, float *min, float *max);
int dfs_hittestLineTri(const Ray3 *ray, const Triangle3 *tri, float *hit, float *normal);
int dfs_hittestLinePoly(const Ray3 *ray, const Polygon3 *poly, float *hit, float *normal);
int dfs_hittestLineCyl(float *hit, float *normal, const Cylinder3 *cylinder,
                       const CylinderSweep *sweep);
int dfs_HitTestLineCylinder(const Ray3 *ray, const LineSegment3 *axis, float rs,
                            float *intersection, float *normal);
float dfs_HitTestDistanceLineSegmentToLineSegmentSquared(const LineSegment3 *p,
                                                         const LineSegment3 *q,
                                                         float segP0[GeomAxes],
                                                         float segP1[GeomAxes]);
#ifdef __cplusplus
}
#endif
