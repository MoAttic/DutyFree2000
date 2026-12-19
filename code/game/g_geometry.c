// SPDX-License-Identifier: GPL-3.0-or-later
// Portable forms of the matched hittest queries.
#include "g_geometry.h"
#include <math.h>
#include <string.h>

static void difference(float *out, const float *a, const float *b) {
    for (int i = 0; i < 3; ++i)
        out[i] = a[i] - b[i];
}

static float dot(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void store(float *out, const float *v) {
    if (out)
        memmove(out, v, 3 * sizeof(float));
}

int geom_boxBox(const float *lo, const float *hi, const float *otherLo, const float *otherHi) {
    for (int i = 0; i < 3; ++i)
        if (lo[i] > otherHi[i] || hi[i] < otherLo[i])
            return 0;
    return 1;
}

int geom_lineSphere(const float *origin, const float *dir, const float *center, float radiusSquared,
                    float *hit, float *normal) {
    float offset[3];
    difference(offset, origin, center);
    float projection = dot(offset, dir);
    float disc = projection * projection - (dot(offset, offset) - radiusSquared);
    if (!(disc >= 0))
        return 0;
    if (hit || normal) {
        float t = -projection - sqrtf(disc);
        float point[3];
        for (int i = 0; i < 3; ++i)
            point[i] = origin[i] + t * dir[i];
        store(hit, point);
        if (normal)
            difference(normal, point, center);
    }
    return 1;
}

int geom_lineBox(const float *origin, const float *dir, const float *lo, const float *hi,
                 float *hit, float *normal) {
    int inside = 1;
    float plane[3], t[3];
    for (int i = 0; i < 3; ++i) {
        t[i] = -1;
        if (origin[i] < lo[i])
            plane[i] = lo[i];
        else if (origin[i] > hi[i])
            plane[i] = hi[i];
        else
            continue;
        inside = 0;
        if (dir[i] != 0)
            t[i] = (plane[i] - origin[i]) / dir[i];
    }
    if (inside) {
        store(hit, origin);
        return 1;
    }
    int axis = t[1] > t[0] ? 1 : 0;
    if (t[2] > t[axis])
        axis = 2;
    if (t[axis] < 0)
        return 0;
    // A later miss leaves the components already written by the guest.
    for (int i = 0; i < 3; ++i) {
        if (i == axis) {
            if (hit)
                hit[i] = plane[i];
            if (normal) {
                normal[0] = normal[1] = normal[2] = 0;
                normal[i] = plane[i] == lo[i] ? -1 : 1;
            }
        } else {
            float value = origin[i] + t[axis] * dir[i];
            if (hit)
                hit[i] = value;
            if (value < lo[i] || value > hi[i])
                return 0;
        }
    }
    return 1;
}

float geom_pointLine(const float *point, const float *start, const float *dir, float *closest) {
    float offset[3], projected[3];
    difference(offset, point, start);
    float t = dot(offset, dir);
    for (int i = 0; i < 3; ++i)
        projected[i] = t * dir[i];
    if (closest)
        for (int i = 0; i < 3; ++i)
            closest[i] = start[i] + projected[i];
    difference(offset, offset, projected);
    return dot(offset, offset);
}

float geom_pointSegment(const float *point, const float *start, const float *end, float *closest) {
    float offset[3], segment[3];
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
            for (int i = 0; i < 3; ++i)
                offset[i] -= t * segment[i];
        }
    }
    if (closest)
        for (int i = 0; i < 3; ++i)
            closest[i] = start[i] + t * segment[i];
    return dot(offset, offset);
}

float geom_segmentPlane(const float *start, const float *end, const float *plane,
                        const float *normal, float *segmentHit, float *planeHit) {
    float a[3], b[3];
    difference(a, start, plane);
    difference(b, end, plane);
    float da = dot(a, normal), db = dot(b, normal);
    if ((da <= 0 && db <= 0) || (da >= 0 && db >= 0)) {
        // Equal distances select the end, including a coplanar segment.
        int first = fabsf(da) < fabsf(db);
        const float *point = first ? start : end;
        float d = first ? da : db;
        if (planeHit)
            for (int i = 0; i < 3; ++i)
                planeHit[i] = point[i] - d * normal[i];
        store(segmentHit, point);
        return d;
    }
    if (segmentHit || planeHit) {
        float t = fabsf(da) / (fabsf(da) + fabsf(db));
        float point[3];
        for (int i = 0; i < 3; ++i)
            point[i] = start[i] + t * (end[i] - start[i]);
        store(planeHit, point);
        store(segmentHit, point);
    }
    return 0;
}
