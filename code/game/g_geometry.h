// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** The number of components in a point or direction. */
enum { GeomAxes = 3 };

/** A ray given by its origin and its direction. */
typedef struct {
    const float *origin, *dir;
} Ray3;

/** A line segment given by its two end points. */
typedef struct {
    const float *start, *end;
} LineSegment3;

/** An axis aligned box given by its low and high corners. */
typedef struct {
    const float *lo, *hi;
} Box3;

int geom_boxBox(const float *lo, const float *hi, const float *otherLo, const float *otherHi);
int geom_lineSphere(const Ray3 *ray, const float *center, float radiusSquared, float *hit,
                    float *normal);
int geom_lineBox(const Ray3 *ray, const Box3 *box, float *hit, float *normal);
float geom_pointLine(const float *point, const float *start, const float *dir, float *closest);
float geom_pointSegment(const float *point, const float *start, const float *end, float *closest);
float geom_segmentPlane(const LineSegment3 *segment, const float *plane, const float *normal,
                        float *segmentHit, float *planeHit);

#ifdef __cplusplus
}
#endif
