// SPDX-License-Identifier: GPL-3.0-or-later
// Portable forms of the matched hittest queries.
#include "g_geometry.h"
#include "g_bytes.h"
#include <math.h>
#include <string.h>

/** The state of a ray as it approaches the planes of a box. */
typedef struct {
    float plane[GeomAxes], t[GeomAxes];
    int axis;
} BoxApproach;

/** Subtracts one point from another component by component. */
static void difference(float *out, const float *a, const float *b) {
    for (int i = 0; i < GeomAxes; ++i) {
        out[i] = a[i] - b[i];
    }
}

/** Takes the dot product of two three component vectors. */
static float dot(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/** Copies a point to an output that the caller may have left out. */
static void store(float *out, const float *v) {
    if (out) {
        bytes_move(out, v, GeomAxes * sizeof(float));
    }
}

/** Tells whether two boxes overlap on every axis. */
int geom_boxBox(const float *lo, const float *hi, const float *otherLo, const float *otherHi) {
    for (int i = 0; i < GeomAxes; ++i) {
        if (lo[i] > otherHi[i] || hi[i] < otherLo[i]) {
            return 0;
        }
    }
    return 1;
}

/** Intersects a ray with a sphere and reports the nearer hit point and its normal. */
int geom_lineSphere(const Ray3 *ray, const float *center, float radiusSquared, float *hit,
                    float *normal) {
    float offset[GeomAxes];
    difference(offset, ray->origin, center);
    float projection = dot(offset, ray->dir);
    float disc = projection * projection - (dot(offset, offset) - radiusSquared);
    if (!(disc >= 0)) {
        return 0;
    }
    if (hit || normal) {
        float t = -projection - sqrtf(disc);
        float point[GeomAxes];
        for (int i = 0; i < GeomAxes; ++i) {
            point[i] = ray->origin[i] + t * ray->dir[i];
        }
        store(hit, point);
        if (normal) {
            difference(normal, point, center);
        }
    }
    return 1;
}

/** Finds the box planes that face the ray origin and the time the ray reaches each. */
static int boxApproach(const Ray3 *ray, const Box3 *box, BoxApproach *approach) {
    int inside = 1;
    for (int i = 0; i < GeomAxes; ++i) {
        approach->t[i] = -1;
        approach->plane[i] = 0;
        if (ray->origin[i] < box->lo[i]) {
            approach->plane[i] = box->lo[i];
        } else if (ray->origin[i] > box->hi[i]) {
            approach->plane[i] = box->hi[i];
        } else {
            continue;
        }
        inside = 0;
        if (ray->dir[i] != 0) {
            approach->t[i] = (approach->plane[i] - ray->origin[i]) / ray->dir[i];
        }
    }
    return inside;
}

/** Picks the axis whose plane the ray reaches last, the one that decides the entry. */
static int boxEntryAxis(const float *t) {
    int axis = t[1] > t[0] ? 1 : 0;
    if (t[2] > t[axis]) {
        axis = 2;
    }
    return axis;
}

/** Writes the hit component and the unit normal of the face the ray enters. */
static void boxEntryFace(const BoxApproach *approach, const Box3 *box, float *hit, float *normal) {
    int i = approach->axis;
    if (hit) {
        hit[i] = approach->plane[i];
    }
    if (normal) {
        normal[0] = normal[1] = normal[2] = 0;
        normal[i] = approach->plane[i] == box->lo[i] ? -1 : 1;
    }
}

/** Walks the axes of the entry point and rejects it when it lies outside the box. */
static int boxFace(const Ray3 *ray, const Box3 *box, const BoxApproach *approach, float *hit,
                   float *normal) {
    // A later miss leaves the components already written by the guest.
    for (int i = 0; i < GeomAxes; ++i) {
        if (i == approach->axis) {
            boxEntryFace(approach, box, hit, normal);
            continue;
        }
        float value = ray->origin[i] + approach->t[approach->axis] * ray->dir[i];
        if (hit) {
            hit[i] = value;
        }
        if (value < box->lo[i] || value > box->hi[i]) {
            return 0;
        }
    }
    return 1;
}

/** Intersects a ray with a box and reports the entry point and the face normal. */
int geom_lineBox(const Ray3 *ray, const Box3 *box, float *hit, float *normal) {
    BoxApproach approach;
    if (boxApproach(ray, box, &approach)) {
        store(hit, ray->origin);
        return 1;
    }
    approach.axis = boxEntryAxis(approach.t);
    if (approach.t[approach.axis] < 0) {
        return 0;
    }
    return boxFace(ray, box, &approach, hit, normal);
}

/** Finds the squared distance from a point to a line and the closest point on it. */
float geom_pointLine(const float *point, const float *start, const float *dir, float *closest) {
    float offset[GeomAxes], projected[GeomAxes];
    difference(offset, point, start);
    float t = dot(offset, dir);
    for (int i = 0; i < GeomAxes; ++i) {
        projected[i] = t * dir[i];
    }
    if (closest) {
        for (int i = 0; i < GeomAxes; ++i) {
            closest[i] = start[i] + projected[i];
        }
    }
    difference(offset, offset, projected);
    return dot(offset, offset);
}

/** Finds the squared distance from a point to a segment and the closest point on it. */
float geom_pointSegment(const float *point, const float *start, const float *end, float *closest) {
    float offset[GeomAxes], segment[GeomAxes];
    difference(offset, point, start);
    difference(segment, end, start);
    float t = dot(offset, segment);
    if (t <= 0) {
        t = 0;
    } else {
        float lengthSquared = dot(segment, segment);
        if (t >= lengthSquared) {
            t = 1;
            difference(offset, offset, segment);
        } else {
            t /= lengthSquared;
            for (int i = 0; i < GeomAxes; ++i) {
                offset[i] -= t * segment[i];
            }
        }
    }
    if (closest) {
        for (int i = 0; i < GeomAxes; ++i) {
            closest[i] = start[i] + t * segment[i];
        }
    }
    return dot(offset, offset);
}

/** Reports the end nearer to the plane when the whole segment lies on one side of it. */
static float nearerEndHit(const LineSegment3 *segment, const float *normal, const float *dist,
                          float *segmentHit, float *planeHit) {
    // Equal distances select the end, including a coplanar segment.
    int first = fabsf(dist[0]) < fabsf(dist[1]);
    const float *point = first ? segment->start : segment->end;
    float d = first ? dist[0] : dist[1];
    if (planeHit) {
        for (int i = 0; i < GeomAxes; ++i) {
            planeHit[i] = point[i] - d * normal[i];
        }
    }
    store(segmentHit, point);
    return d;
}

/** Reports the point where a segment that straddles the plane crosses it. */
static void crossingHit(const LineSegment3 *segment, const float *dist, float *segmentHit,
                        float *planeHit) {
    if (!segmentHit && !planeHit) {
        return;
    }
    float t = fabsf(dist[0]) / (fabsf(dist[0]) + fabsf(dist[1]));
    float point[GeomAxes];
    for (int i = 0; i < GeomAxes; ++i) {
        point[i] = segment->start[i] + t * (segment->end[i] - segment->start[i]);
    }
    store(planeHit, point);
    store(segmentHit, point);
}

/** Intersects a segment with a plane and reports the hit points on both. */
float geom_segmentPlane(const LineSegment3 *segment, const float *plane, const float *normal,
                        float *segmentHit, float *planeHit) {
    float a[GeomAxes], b[GeomAxes], dist[2];
    difference(a, segment->start, plane);
    difference(b, segment->end, plane);
    dist[0] = dot(a, normal);
    dist[1] = dot(b, normal);
    if (dist[0] <= 0 && dist[1] <= 0) {
        return nearerEndHit(segment, normal, dist, segmentHit, planeHit);
    }
    if (dist[0] >= 0 && dist[1] >= 0) {
        return nearerEndHit(segment, normal, dist, segmentHit, planeHit);
    }
    crossingHit(segment, dist, segmentHit, planeHit);
    return 0;
}
