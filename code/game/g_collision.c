// SPDX-License-Identifier: GPL-3.0-or-later
// Portable forms of matched Decomp hittest routines.
#include "g_collision.h"
#include "g_util.h"
#include <float.h>
#include <math.h>
#include <stddef.h>

/** Smallest gap that still counts as a touch between a moving circle and a point. */
static const float kContactEpsilon = 1e-5f;

/** Smallest determinant for which two segments are treated as not parallel. */
static const float kParallelEpsilon = 1e-05f;

/** The time value the circle queries return when the circle never reaches the wall. */
static const float kNoContactTime = 2.0f;

/** One wall of a circle sweep with the values every step of the test shares. */
typedef struct {
    const CircleSweep *sweep;
    const Point2 *a, *b;
    float len, inv, lx, ly, l2;
    float *norm;
} WallSweep;

/** The outcome of a wall step: a final answer for the caller or a time that needs clamping. */
typedef struct {
    int final;
    float value;
} WallTime;

/** The inputs of the polygon and triangle face tests. */
typedef struct {
    const Ray3 *ray;
    const float *n;
    const Triangle3 *tri;
    const Polygon3 *poly;
} FaceQuery;

/** The terms of the least squares fit between two segments and the fitted parameters. */
typedef struct {
    float a00, a01, a11, b0, b1, c;
    float s, t, sqr;
    float d0[GeomAxes], d1[GeomAxes];
} SegmentFit;

/** The setup of a cylinder test that both the parallel and the skew case read. */
typedef struct {
    const Ray3 *ray;
    const LineSegment3 *ends;
    float rs;
    float axis[GeomAxes], rc[GeomAxes];
} CylinderSetup;

/** Moves a circle toward a point and reports the time of contact and the contact normal. */
float dfs_hittestMoveCircleToPoint(const CircleSweep *sweep, const Point2 *point, float *norm) {
    float x = sweep->x, y = sweep->y, r = sweep->radius, dx = sweep->dx, dy = sweep->dy;
    float ex = point->x - x, ey = point->y - y;
    float cross = ey * dx - ex * dy;
    if (r < cross || r < -cross) {
        return FLT_MAX;
    }
    float s = sqrtf((r + cross) * (r - cross));
    float t = ex * dx + ey * dy - s;
    if (t > -kContactEpsilon && t < 0) {
        t = 0;
    }
    if (t < 0) {
        if (norm) {
            norm[0] = -dx;
            norm[1] = -dy;
        }
        return t * t + cross * cross < r * r - kContactEpsilon ? 0 : FLT_MAX;
    }
    if (norm) {
        float nx = -(s * dx) + cross * dy, ny = -(s * dy) + cross * (-dx);
        float inv = util_normalScale(sqrtf(nx * nx + ny * ny));
        norm[0] = nx * inv;
        norm[1] = ny * inv;
    }
    return t;
}

/** Moves a circle toward a point with the step already scaled to unit length. */
static float sweepToPoint(const WallSweep *w, const Point2 *point) {
    CircleSweep unit = *w->sweep;
    unit.dx = w->sweep->dx * w->inv;
    unit.dy = w->sweep->dy * w->inv;
    return dfs_hittestMoveCircleToPoint(&unit, point, w->norm);
}

/** Decides the contact time of a circle that moves along the face of a wall. */
static WallTime sweepAlongFace(const WallSweep *w, float qx, float qy) {
    const CircleSweep *s = w->sweep;
    float il = 1.0f / sqrtf(w->l2);
    float nx = w->ly * il;
    float ny = -w->lx * il;
    if (w->norm) {
        w->norm[0] = nx;
        w->norm[1] = ny;
    }
    float d0 = nx * qx + ny * qy;
    float d1 = nx * (s->x + s->dx - w->a->x) + ny * (s->y + s->dy - w->a->y);
    float r = s->radius;
    if (d0 == d1) {
        return (WallTime){1, kNoContactTime};
    }
    if (d0 < d1) {
        if (r <= d0 || d1 <= -r) {
            return (WallTime){0, w->len};
        }
        if (d0 <= -r) {
            return (WallTime){0, -d0 - r};
        }
        return (WallTime){1, kNoContactTime};
    }
    if (r <= d1 || d0 <= -r) {
        return (WallTime){0, w->len};
    }
    if (r <= d0) {
        return (WallTime){0, d0 - r};
    }
    return (WallTime){1, kNoContactTime};
}

/** Decides the contact time of a circle against a wall of positive length. */
static WallTime sweepAgainstWall(const WallSweep *w) {
    const CircleSweep *s = w->sweep;
    if (w->ly * s->dx - w->lx * s->dy >= 0.0f) {
        return (WallTime){1, kNoContactTime};
    }
    float qx = s->x - w->a->x;
    float qy = s->y - w->a->y;
    if (w->ly * qx - w->lx * qy < 0.0f) {
        return (WallTime){1, 1.0f};
    }
    float proj = qx * w->lx + qy * w->ly;
    if (proj < 0.0f) {
        return (WallTime){0, sweepToPoint(w, w->a)};
    }
    if (w->l2 < proj) {
        return (WallTime){0, sweepToPoint(w, w->b)};
    }
    return sweepAlongFace(w, qx, qy);
}

/** Moves a circle toward a wall segment and reports the share of the step before contact. */
float dfs_hittestMoveCircleToLine(const CircleSweep *sweep, const Point2 *a, const Point2 *b,
                                  float *norm) {
    float len = sqrtf(sweep->dx * sweep->dx + sweep->dy * sweep->dy);
    if (len == 0.0f) {
        return kNoContactTime;
    }
    WallSweep w = {.sweep = sweep, .a = a, .b = b, .len = len, .inv = 1.0f / len, .norm = norm};
    w.lx = b->x - a->x;
    w.ly = b->y - a->y;
    w.l2 = w.lx * w.lx + w.ly * w.ly;
    WallTime hit = w.l2 > 0.0f ? sweepAgainstWall(&w) : (WallTime){0, sweepToPoint(&w, b)};
    if (hit.final) {
        return hit.value;
    }
    if (len <= hit.value) {
        return 1.0f;
    }
    if (hit.value <= 0.0f) {
        return 0.0f;
    }
    return hit.value * w.inv;
}

/** Moves a circle toward another circle and reports the share of the step before contact. */
float dfs_hittestMoveCircleToCircle(const CircleSweep *sweep, const Circle2 *other, float *normal) {
    float inverseLength = util_normalScale(sqrtf(sweep->dx * sweep->dx + sweep->dy * sweep->dy));
    CircleSweep unit = {sweep->x, sweep->y, sweep->radius + other->radius,
                        sweep->dx * inverseLength, sweep->dy * inverseLength};
    Point2 centre = {other->x, other->y};
    float distance = dfs_hittestMoveCircleToPoint(&unit, &centre, normal);

    if (distance >= 1.0f) {
        return 1.0f;
    }
    if (distance <= 0.0f) {
        return 0.0f;
    }
    return distance * inverseLength;
}

// Compare slab intervals as ratios so zero directions need no division.
/** Tells whether a ray reaches a box by comparing slab intervals as ratios. */
int dfs_hittestLineBox(float *origin, float *direction, float *min, float *max) {
    float lo[GeomAxes], hi[GeomAxes], d[GeomAxes];
    for (int i = 0; i < GeomAxes; i++) {
        d[i] = direction[i];
        lo[i] = min[i] - origin[i];
        hi[i] = max[i] - origin[i];
        if (d[i] < 0) {
            d[i] = -d[i];
            lo[i] = -lo[i];
            hi[i] = -hi[i];
        }
        if (lo[i] < 0 && hi[i] < 0) {
            return 0;
        }
        if (hi[i] < lo[i]) {
            float tmp = lo[i];
            lo[i] = hi[i];
            hi[i] = tmp;
        }
    }
    int near = lo[1] * d[0] < lo[0] * d[1] ? 0 : 1;
    int far = hi[0] * d[1] < hi[1] * d[0] ? 0 : 1;
    if (hi[1 - near] * d[near] < lo[near] * d[1 - near]) {
        return 0;
    }
    float t = lo[near] * d[2];
    if (t < lo[2] * d[near]) {
        return !(hi[far] * d[2] < lo[2] * d[far]);
    }
    return !(hi[2] * d[near] < t);
}

/** Takes the dot product of two three component vectors. */
static float dot(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/** Takes the cross product of two three component vectors. */
static void cross(float *c, const float *a, const float *b) {
    for (int i = 0; i < GeomAxes; i++) {
        int j = (i + 1) % GeomAxes, k = (i + 2) % GeomAxes;
        c[i] = a[j] * b[k] - a[k] * b[j];
    }
}

/** Subtracts one three component vector from another. */
static void sub(float *out, const float *a, const float *b) {
    for (int i = 0; i < GeomAxes; i++) {
        out[i] = a[i] - b[i];
    }
}

/** Copies a three component vector. */
static void copy3(float *out, const float *in) {
    for (int i = 0; i < GeomAxes; i++) {
        out[i] = in[i];
    }
}

/** Takes the cross product of one edge with the vector from its end to the hit point. */
static void edge(float *out, const float *a, const float *b, const float *hit) {
    float e[GeomAxes], w[GeomAxes];
    sub(e, b, a);
    sub(w, b, hit);
    cross(out, e, w);
}

/** Tells whether a hit point lies inside the polygon of a face query. */
static int insidePolygon(const FaceQuery *q, const float *hit) {
    const Polygon3 *poly = q->poly;
    float c0[GeomAxes], c1[GeomAxes];
    edge(c0, poly->verts[poly->indices[poly->count - 1]], poly->verts[poly->indices[0]], hit);
    for (int i = 1; i < poly->count; i++) {
        edge(c1, poly->verts[poly->indices[i - 1]], poly->verts[poly->indices[i]], hit);
        if (dot(c0, c1) < 0) {
            return 0;
        }
        copy3(c0, c1);
    }
    return 1;
}

/** Tells whether a hit point lies inside the triangle of a face query. */
static int insideTriangle(const FaceQuery *q, const float *hit) {
    const Triangle3 *tri = q->tri;
    float c0[GeomAxes], c1[GeomAxes];
    edge(c0, tri->v0, tri->v1, hit);
    edge(c1, tri->v1, tri->v2, hit);
    if (dot(c0, c1) < 0) {
        return 0;
    }
    edge(c1, tri->v2, tri->v0, hit);
    return !(dot(c0, c1) < 0);
}

/** Intersects the ray of a face query with its plane and tests the hit against the face. */
static int face(const FaceQuery *q, float *hitOut, float *normalOut) {
    const float *v0 = q->poly ? q->poly->verts[q->poly->indices[0]] : q->tri->v0;
    float denom = dot(q->n, q->ray->dir);
    if (q->poly ? denom >= 0 : denom == 0) {
        return 0;
    }
    float t = (dot(q->n, v0) - dot(q->n, q->ray->origin)) / denom;
    if (t < 0) {
        return 0;
    }
    float hit[GeomAxes];
    for (int i = 0; i < GeomAxes; i++) {
        hit[i] = q->ray->origin[i] + t * q->ray->dir[i];
    }
    if (!(q->poly ? insidePolygon(q, hit) : insideTriangle(q, hit))) {
        return 0;
    }
    if (hitOut) {
        copy3(hitOut, hit);
    }
    if (normalOut) {
        copy3(normalOut, q->n);
    }
    return 1;
}

/** Intersects a ray with a triangle and reports the hit point and the plane normal. */
int dfs_hittestLineTri(const Ray3 *ray, const Triangle3 *tri, float *hit, float *normal) {
    float e[GeomAxes], w[GeomAxes], n[GeomAxes];
    sub(e, tri->v1, tri->v0);
    sub(w, tri->v2, tri->v0);
    cross(n, e, w);
    FaceQuery query = {.ray = ray, .n = n, .tri = tri, .poly = NULL};
    return face(&query, hit, normal);
}

/** Intersects a ray with a convex polygon and reports the hit point and the plane normal. */
int dfs_hittestLinePoly(const Ray3 *ray, const Polygon3 *poly, float *hit, float *normal) {
    FaceQuery query = {.ray = ray, .n = poly->n, .tri = NULL, .poly = poly};
    return face(&query, hit, normal);
}

/** Intersects a moving point with an upright cylinder and reports the hit and its normal. */
int dfs_hittestLineCyl(float *hit, float *normal, const Cylinder3 *cylinder,
                       const CylinderSweep *sweep) {
    float cx = cylinder->cx, cy = cylinder->cy, cz = cylinder->cz;
    float r = cylinder->radius, h = cylinder->height;
    float dx = sweep->dx, dy = sweep->dy, dz = sweep->dz;
    float px = sweep->px, py = sweep->py, pz = sweep->pz;
    float ex = px - cx, ez = pz - cz, inv = util_normalScale(sqrtf(dx * dx + dz * dz));
    float offset = (ez * dx - ex * dz) * inv;
    if (r < offset || r < -offset) {
        return 0;
    }
    float d = (ex * dx + ez * dz) * -inv, s = sqrtf((r + offset) * (r - offset));
    float a = d - s, b = d + s;
    const int hitsNear = a < 0 && r * r < a * a + offset * offset;
    const int hitsFar = b < 0 && r * r < b * b + offset * offset;
    if (hitsNear || hitsFar) {
        return 0;
    }
    float y = py + a * dy, y2 = py + b * dy;
    const int above = y > cy + h && y2 > cy + h;
    const int below = y < cy && y2 < cy;
    if (above || below) {
        return 0;
    }
    hit[0] = px + a * dx;
    hit[1] = y;
    hit[2] = pz + a * dz;
    normal[0] = -dx;
    normal[1] = -dy;
    normal[2] = -dz;
    return 1;
}

/** Handles a ray that runs parallel to the cylinder axis and hits one of its caps. */
static int cylinderParallel(const CylinderSetup *c, float *intersection, float *normal) {
    const float *origin = c->ray->origin;
    float d = dot(c->rc, c->axis), m[GeomAxes], v[GeomAxes], rc[GeomAxes];
    for (int i = 0; i < GeomAxes; i++) {
        v[i] = c->rc[i] - d * c->axis[i];
        m[i] = -c->axis[i];
    }
    if (c->rs < dot(v, v)) {
        return 0;
    }
    sub(rc, origin, c->ends->end);
    float t = dot(rc, m);
    int first = fabsf(d) < fabsf(t);
    if (intersection) {
        for (int i = 0; i < GeomAxes; i++) {
            intersection[i] = origin[i] - (first ? d * c->axis[i] : t * m[i]);
        }
    }
    if (normal) {
        for (int i = 0; i < GeomAxes; i++) {
            normal[i] = first ? m[i] : c->axis[i];
        }
    }
    return 1;
}

/** Finds the points where a skew ray enters and leaves the infinite cylinder. */
static void cylinderEntryExit(const CylinderSetup *c, const float *n, float inv, float dd,
                              float points[2][GeomAxes]) {
    float *pin = points[0], *pout = points[1];
    float o[GeomAxes], v[GeomAxes];
    const float *dir = c->ray->dir;
    cross(o, n, c->axis);
    cross(v, c->rc, c->axis);
    float t = -dot(v, n) * inv;
    inv = 1.0f / sqrtf(dot(o, o));
    for (int i = 0; i < GeomAxes; i++) {
        o[i] *= inv;
    }
    float s = fabsf(sqrtf(c->rs - dd) / dot(dir, o));
    for (int i = 0; i < GeomAxes; i++) {
        pin[i] = c->ray->origin[i] + (t - s) * dir[i];
        pout[i] = c->ray->origin[i] + (t + s) * dir[i];
    }
}

/** Tells whether the entry and exit points both lie beyond one end cap of the cylinder. */
static int beyondEnd(const CylinderSetup *c, const float *end, float points[2][GeomAxes],
                     float *along, int positive) {
    float v[GeomAxes], w[GeomAxes];
    sub(v, points[0], end);
    sub(w, points[1], end);
    *along = dot(v, c->axis);
    return positive ? *along > 0 && dot(w, c->axis) > 0 : *along < 0 && dot(w, c->axis) < 0;
}

/** Handles a skew ray: it must cut the infinite cylinder between the two caps. */
static int cylinderSkew(const CylinderSetup *c, const float *crossAxis, float len,
                        float *intersection, float *normal) {
    float n[GeomAxes];
    float inv = 1.0f / len;
    for (int i = 0; i < GeomAxes; i++) {
        n[i] = crossAxis[i] * inv;
    }
    float d = fabsf(dot(c->rc, n)), dd = d * d;
    if (c->rs < dd) {
        return 0;
    }
    if (!intersection && !normal) {
        return 1;
    }
    float points[2][GeomAxes], along;
    float *pin = points[0];
    cylinderEntryExit(c, n, inv, dd, points);
    if (beyondEnd(c, c->ends->end, points, &along, 1)) {
        return 0;
    }
    if (beyondEnd(c, c->ends->start, points, &along, 0)) {
        return 0;
    }
    if (intersection) {
        copy3(intersection, pin);
    }
    // Preserve the matched routine's subtraction order and unscaled normal.
    if (normal) {
        for (int i = 0; i < GeomAxes; i++) {
            normal[i] = pin[i] - (c->ends->start[i] - along * c->axis[i]);
        }
    }
    return 1;
}

/** Intersects a ray with a capped cylinder given by its axis ends and squared radius. */
int dfs_HitTestLineCylinder(const Ray3 *ray, const LineSegment3 *axis, float rs,
                            float *intersection, float *normal) {
    CylinderSetup c = {.ray = ray, .ends = axis, .rs = rs};
    float n[GeomAxes];
    sub(c.axis, axis->end, axis->start);
    float inv = util_normalScale(sqrtf(dot(c.axis, c.axis)));
    for (int i = 0; i < GeomAxes; i++) {
        c.axis[i] *= inv;
    }
    cross(n, ray->dir, c.axis);
    sub(c.rc, ray->origin, axis->start);
    float len = sqrtf(dot(n, n));
    if (len == 0) {
        return cylinderParallel(&c, intersection, normal);
    }
    return cylinderSkew(&c, n, len, intersection, normal);
}

// Keep double intermediates for the original segment region tests and quadratic.
/** Gives the absolute value of a float. */
static float magnitude(float x) {
    return x >= 0 ? x : -x;
}

/** Fits the end of the first segment at its far end and picks the best point of the second. */
static void fitSOne(SegmentFit *f) {
    f->s = 1.0f;
    float tmp = f->a01 + f->b1;
    if (tmp >= 0.0f) {
        f->t = 0.0f;
        f->sqr = f->a00 + 2.0f * f->b0 + f->c;
    } else if (-tmp >= f->a11) {
        f->t = 1.0f;
        f->sqr = f->a00 + f->a11 + f->c + 2.0f * (f->b0 + tmp);
    } else {
        f->t = -tmp / f->a11;
        f->sqr = tmp * f->t + f->a00 + 2.0f * f->b0 + f->c;
    }
}

/** Fits the start of the first segment and picks the best point of the second. */
static void fitSZero(SegmentFit *f) {
    f->s = 0.0f;
    if (f->b1 >= 0.0f) {
        f->t = 0.0f;
        f->sqr = f->c;
    } else if (-f->b1 >= f->a11) {
        f->t = 1.0f;
        f->sqr = f->a11 + 2.0f * f->b1 + f->c;
    } else {
        f->t = -f->b1 / f->a11;
        f->sqr = f->b1 * f->t + f->c;
    }
}

/** Fits the start of the second segment and picks the best point of the first. */
static void fitTZero(SegmentFit *f) {
    f->t = 0.0f;
    if (f->b0 >= 0.0f) {
        f->s = 0.0f;
        f->sqr = f->c;
    } else if (-f->b0 >= f->a00) {
        f->s = 1.0f;
        f->sqr = f->a00 + 2.0f * f->b0 + f->c;
    } else {
        f->s = -f->b0 / f->a00;
        f->sqr = f->b0 * f->s + f->c;
    }
}

/** Fits the far end of the second segment and picks the best point of the first. */
static void fitTOne(SegmentFit *f) {
    f->t = 1.0f;
    float tmp = f->a01 + f->b0;
    if (tmp >= 0.0f) {
        f->s = 0.0f;
        f->sqr = f->a11 + 2.0f * f->b1 + f->c;
    } else if (-tmp >= f->a00) {
        f->s = 1.0f;
        f->sqr = f->a00 + f->a11 + f->c + 2.0f * (f->b1 + tmp);
    } else {
        f->s = -tmp / f->a00;
        f->sqr = tmp * f->s + f->a11 + 2.0f * f->b1 + f->c;
    }
}

/** Fits the far end of the second segment when the first segment cannot reach past its end. */
static void fitTOneWithin(SegmentFit *f, float tmp) {
    f->t = 1.0f;
    if (tmp >= 0.0f) {
        f->s = 0.0f;
        f->sqr = f->a11 + 2.0f * f->b1 + f->c;
    } else {
        f->s = -tmp / f->a00;
        f->sqr = tmp * f->s + f->a11 + 2.0f * f->b1 + f->c;
    }
}

/** Fits the region where the first parameter is past its end and the second is past its end. */
static void fitRegion2(SegmentFit *f) {
    float tmp = f->a01 + f->b0;
    if (-tmp <= f->a00) {
        fitTOneWithin(f, tmp);
    } else {
        fitSOne(f);
    }
}

/** Fits the region where the first parameter is past its end and the second is before its start. */
static void fitRegion8(SegmentFit *f) {
    if (-f->b0 < f->a00) {
        fitTZero(f);
    } else {
        fitSOne(f);
    }
}

/** Fits the region where the first parameter is before its start and the second is past its end. */
static void fitRegion4(SegmentFit *f) {
    float tmp = f->a01 + f->b0;
    if (tmp < 0.0f) {
        fitTOne(f);
    } else {
        fitSZero(f);
    }
}

/** Fits the region where both parameters are before their start. */
static void fitRegion6(SegmentFit *f) {
    if (f->b0 < 0.0f) {
        fitTZero(f);
    } else {
        fitSZero(f);
    }
}

/** Fits the region where the first parameter lies inside its segment. */
static void fitMiddle(SegmentFit *f, float det) {
    if (!(f->t >= 0.0f)) {
        fitTZero(f);
        return;
    }
    if (!(f->t <= det)) {
        fitTOne(f);
        return;
    }
    float inv = 1.0f / det;
    f->s *= inv;
    f->t *= inv;
    f->sqr = f->s * (f->a00 * f->s + f->a01 * f->t + 2.0f * f->b0) +
             f->t * (f->a01 * f->s + f->a11 * f->t + 2.0f * f->b1) + f->c;
}

/** Fits the regions where the first parameter is past the end of its segment. */
static void fitHigh(SegmentFit *f, float det) {
    if (!(f->t >= 0.0f)) {
        fitRegion8(f);
    } else if (f->t <= det) {
        fitSOne(f);
    } else {
        fitRegion2(f);
    }
}

/** Fits the regions where the first parameter is before the start of its segment. */
static void fitLow(SegmentFit *f, float det) {
    if (!(f->t >= 0.0f)) {
        fitRegion6(f);
    } else if (f->t <= det) {
        fitSZero(f);
    } else {
        fitRegion4(f);
    }
}

/** Fits two segments that are not parallel by sorting the unclamped solution into a region. */
static void fitSkew(SegmentFit *f, float det) {
    f->s = f->a01 * f->b1 - f->a11 * f->b0;
    f->t = f->a01 * f->b0 - f->a00 * f->b1;
    if (!(f->s >= 0.0f)) {
        fitLow(f, det);
    } else if (f->s <= det) {
        fitMiddle(f, det);
    } else {
        fitHigh(f, det);
    }
}

/** Fits two parallel segments when the second runs against the first. */
static void fitParallelAgainst(SegmentFit *f) {
    if (f->b0 >= 0.0f) {
        f->t = 0.0f;
        f->s = 0.0f;
        f->sqr = f->c;
    } else if (-f->b0 <= f->a00) {
        f->t = 0.0f;
        f->s = -f->b0 / f->a00;
        f->sqr = f->b0 * f->s + f->c;
    } else {
        float tmp = f->a00 + f->b0;
        f->s = 1.0f;
        if (-tmp >= f->a01) {
            f->t = 1.0f;
            f->sqr = f->a00 + f->a11 + f->c + 2.0f * (f->a01 + f->b0 + f->b1);
        } else {
            f->t = -tmp / f->a01;
            f->sqr =
                f->a00 + 2.0f * f->b0 + f->c + f->t * (f->a11 * f->t + 2.0f * (f->a01 + f->b1));
        }
    }
}

/** Fits two parallel segments when the second runs along the first. */
static void fitParallelAlong(SegmentFit *f) {
    if (-f->b0 >= f->a00) {
        f->t = 0.0f;
        f->s = 1.0f;
        f->sqr = f->a00 + 2.0f * f->b0 + f->c;
    } else if (f->b0 <= 0.0f) {
        f->s = -f->b0 / f->a00;
        f->t = 0.0f;
        f->sqr = f->b0 * f->s + f->c;
    } else {
        f->s = 0.0f;
        if (f->b0 >= -f->a01) {
            f->t = 1.0f;
            f->sqr = f->a11 + 2.0f * f->b1 + f->c;
        } else {
            f->t = -f->b0 / f->a01;
            f->sqr = f->c + f->t * (2.0f * f->b1 + f->a11 * f->t);
        }
    }
}

/** Builds the fit terms of two segments and returns the determinant of the fit. */
static float segmentSetup(const LineSegment3 *p, const LineSegment3 *q, SegmentFit *f) {
    float diff[GeomAxes];
    sub(diff, p->start, q->start);
    sub(f->d0, p->end, p->start);
    sub(f->d1, q->end, q->start);
    f->a00 = dot(f->d0, f->d0);
    f->a01 = -dot(f->d0, f->d1);
    f->a11 = dot(f->d1, f->d1);
    f->b0 = dot(diff, f->d0);
    f->b1 = -dot(diff, f->d1);
    f->c = dot(diff, diff);
    return magnitude(f->a00 * f->a11 - f->a01 * f->a01);
}

/** Finds the squared distance between two segments and the closest point on each. */
float dfs_HitTestDistanceLineSegmentToLineSegmentSquared(const LineSegment3 *p,
                                                         const LineSegment3 *q,
                                                         float segP0[GeomAxes],
                                                         float segP1[GeomAxes]) {
    SegmentFit f;
    float det = segmentSetup(p, q, &f);
    if (det >= kParallelEpsilon) {
        fitSkew(&f, det);
    } else if (f.a01 > 0.0f) {
        fitParallelAgainst(&f);
    } else {
        fitParallelAlong(&f);
    }
    if (segP0) {
        for (int i = 0; i < GeomAxes; i++) {
            segP0[i] = p->start[i] + f.s * f.d0[i];
        }
    }
    if (segP1) {
        for (int i = 0; i < GeomAxes; i++) {
            segP1[i] = q->start[i] + f.t * f.d1[i];
        }
    }
    return magnitude(f.sqr);
}
