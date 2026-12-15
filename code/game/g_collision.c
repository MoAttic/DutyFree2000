// SPDX-License-Identifier: GPL-3.0-or-later
// Portable forms of matched Decomp hittest routines.
#include "g_collision.h"
#include "g_util.h"
#include <float.h>
#include <math.h>

float dfs_hittestMoveCircleToPoint(float x, float y, float r, float dx, float dy, float px,
                                   float py, float *norm) {
    float ex = px - x, ey = py - y;
    float cross = ey * dx - ex * dy;
    if (r < cross || r < -cross)
        return FLT_MAX;
    float s = sqrtf((r + cross) * (r - cross));
    float t = ex * dx + ey * dy - s;
    if (t > -1e-5f && t < 0)
        t = 0;
    if (t < 0) {
        if (norm) {
            norm[0] = -dx;
            norm[1] = -dy;
        }
        return t * t + cross * cross < r * r - 1e-5f ? 0 : FLT_MAX;
    }
    if (norm) {
        float nx = -(s * dx) + cross * dy, ny = -(s * dy) + cross * (-dx);
        float inv = util_normalScale(sqrtf(nx * nx + ny * ny));
        norm[0] = nx * inv;
        norm[1] = ny * inv;
    }
    return t;
}
float dfs_hittestMoveCircleToLine(float x, float y, float r, float dx, float dy, float ax, float ay,
                                  float bx, float by, float *norm) {
    float len = sqrtf(dx * dx + dy * dy);
    float lx, ly, inv, l2, qx, qy, proj, il, nx, ny, d0, d1, t;

    if (len == 0.0f) {
        return 2.0f;
    }
    lx = bx - ax;
    ly = by - ay;
    inv = 1.0f / len;
    l2 = lx * lx + ly * ly;
    if (l2 > 0.0f) {
        if (ly * dx - lx * dy >= 0.0f) {
            return 2.0f;
        }
        qx = x - ax;
        qy = y - ay;
        if (ly * qx - lx * qy < 0.0f) {
            return 1.0f;
        }
        proj = qx * lx + qy * ly;
        if (proj < 0.0f) {
            t = dfs_hittestMoveCircleToPoint(x, y, r, dx * inv, dy * inv, ax, ay, norm);
        } else if (l2 < proj) {
            t = dfs_hittestMoveCircleToPoint(x, y, r, dx * inv, dy * inv, bx, by, norm);
        } else {
            il = 1.0f / sqrtf(l2);
            nx = ly * il;
            ny = -lx * il;
            if (norm) {
                norm[0] = nx;
                norm[1] = ny;
            }
            d0 = nx * qx + ny * qy;
            d1 = nx * (x + dx - ax) + ny * (y + dy - ay);
            if (d0 == d1)
                return 2.0f;
            if (d0 < d1) {
                if (r <= d0 || d1 <= -r) {
                    t = len;
                } else if (d0 <= -r) {
                    t = -d0 - r;
                } else {
                    return 2.0f;
                }
            } else {
                if (r <= d1 || d0 <= -r) {
                    t = len;
                } else if (r <= d0) {
                    t = d0 - r;
                } else {
                    return 2.0f;
                }
            }
        }
    } else {
        t = dfs_hittestMoveCircleToPoint(x, y, r, dx * inv, dy * inv, bx, by, norm);
    }
    if (len <= t) {
        return 1.0f;
    }
    if (t <= 0.0f) {
        return 0.0f;
    }
    return t * inv;
}
float dfs_hittestMoveCircleToCircle(float x, float y, float radius, float dx, float dy,
                                    float otherX, float otherY, float otherRadius, float *normal) {
    float inverseLength = util_normalScale(sqrtf(dx * dx + dy * dy));
    float distance = dfs_hittestMoveCircleToPoint(x, y, radius + otherRadius, dx * inverseLength,
                                                  dy * inverseLength, otherX, otherY, normal);

    if (distance >= 1.0f) {
        return 1.0f;
    }
    if (distance <= 0.0f) {
        return 0.0f;
    }
    return distance * inverseLength;
}

// Compare slab intervals as ratios so zero directions need no division.
int dfs_hittestLineBox(float *origin, float *direction, float *min, float *max) {
    float lo[3], hi[3], d[3];
    for (int i = 0; i < 3; i++) {
        d[i] = direction[i];
        lo[i] = min[i] - origin[i];
        hi[i] = max[i] - origin[i];
        if (d[i] < 0) {
            d[i] = -d[i];
            lo[i] = -lo[i];
            hi[i] = -hi[i];
        }
        if (lo[i] < 0 && hi[i] < 0)
            return 0;
        if (hi[i] < lo[i]) {
            float tmp = lo[i];
            lo[i] = hi[i];
            hi[i] = tmp;
        }
    }
    int near = lo[1] * d[0] < lo[0] * d[1] ? 0 : 1;
    int far = hi[0] * d[1] < hi[1] * d[0] ? 0 : 1;
    if (hi[1 - near] * d[near] < lo[near] * d[1 - near])
        return 0;
    float t = lo[near] * d[2];
    if (t < lo[2] * d[near])
        return !(hi[far] * d[2] < lo[2] * d[far]);
    return !(hi[2] * d[near] < t);
}
static float dot(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
static void cross(float *c, const float *a, const float *b) {
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        c[i] = a[j] * b[k] - a[k] * b[j];
    }
}
static void sub(float *out, const float *a, const float *b) {
    for (int i = 0; i < 3; i++)
        out[i] = a[i] - b[i];
}
static void edge(float *out, const float *a, const float *b, const float *hit) {
    float e[3], w[3];
    sub(e, b, a);
    sub(w, b, hit);
    cross(out, e, w);
}
static int face(float *origin, float *dir, float *v0, float *v1, float *v2, float verts[][3],
                unsigned char *indices, int count, float *n, float *hitOut, float *normalOut) {
    float denom = dot(n, dir);
    if (indices ? denom >= 0 : denom == 0)
        return 0;
    float t = (dot(n, v0) - dot(n, origin)) / denom;
    if (t < 0)
        return 0;
    float hit[3], c0[3], c1[3];
    for (int i = 0; i < 3; i++)
        hit[i] = origin[i] + t * dir[i];
    if (indices) {
        edge(c0, verts[indices[count - 1]], v0, hit);
        for (int i = 1; i < count; i++) {
            edge(c1, verts[indices[i - 1]], verts[indices[i]], hit);
            if (dot(c0, c1) < 0)
                return 0;
            for (int j = 0; j < 3; j++)
                c0[j] = c1[j];
        }
    } else {
        edge(c0, v0, v1, hit);
        edge(c1, v1, v2, hit);
        if (dot(c0, c1) < 0)
            return 0;
        edge(c1, v2, v0, hit);
        if (dot(c0, c1) < 0)
            return 0;
    }
    if (hitOut)
        for (int i = 0; i < 3; i++)
            hitOut[i] = hit[i];
    if (normalOut)
        for (int i = 0; i < 3; i++)
            normalOut[i] = n[i];
    return 1;
}
int dfs_hittestLineTri(float *origin, float *dir, float *v0, float *v1, float *v2, float *hit,
                       float *normal) {
    float e[3], w[3], n[3];
    sub(e, v1, v0);
    sub(w, v2, v0);
    cross(n, e, w);
    return face(origin, dir, v0, v1, v2, 0, 0, 3, n, hit, normal);
}
int dfs_hittestLinePoly(float *origin, float *dir, float verts[][3], unsigned char *indices,
                        int count, float *n, float *hit, float *normal) {
    return face(origin, dir, verts[indices[0]], 0, 0, verts, indices, count, n, hit, normal);
}
int dfs_hittestLineCyl(float *hit, float *normal, float cx, float cy, float cz, float r, float h,
                       float dx, float dy, float dz, float px, float py, float pz) {
    float ex = px - cx, ez = pz - cz, inv = util_normalScale(sqrtf(dx * dx + dz * dz));
    float offset = (ez * dx - ex * dz) * inv;
    if (r < offset || r < -offset)
        return 0;
    float d = (ex * dx + ez * dz) * -inv, s = sqrtf((r + offset) * (r - offset));
    float a = d - s, b = d + s;
    if ((a < 0 && r * r < a * a + offset * offset) || (b < 0 && r * r < b * b + offset * offset))
        return 0;
    float y = py + a * dy, y2 = py + b * dy;
    if ((y > cy + h && y2 > cy + h) || (y < cy && y2 < cy))
        return 0;
    hit[0] = px + a * dx;
    hit[1] = y;
    hit[2] = pz + a * dz;
    normal[0] = -dx;
    normal[1] = -dy;
    normal[2] = -dz;
    return 1;
}
int dfs_HitTestLineCylinder(const float *origin, const float *dir, const float *p0, const float *p1,
                            float rs, float *intersection, float *normal) {
    float axis[3], n[3], rc[3], v[3];
    sub(axis, p1, p0);
    float inv = util_normalScale(sqrtf(dot(axis, axis)));
    for (int i = 0; i < 3; i++)
        axis[i] *= inv;
    cross(n, dir, axis);
    sub(rc, origin, p0);
    float len = sqrtf(dot(n, n));
    if (len == 0) {
        float d = dot(rc, axis), m[3];
        for (int i = 0; i < 3; i++) {
            v[i] = rc[i] - d * axis[i];
            m[i] = -axis[i];
        }
        if (rs < dot(v, v))
            return 0;
        sub(rc, origin, p1);
        float t = dot(rc, m);
        int first = fabsf(d) < fabsf(t);
        if (intersection)
            for (int i = 0; i < 3; i++)
                intersection[i] = origin[i] - (first ? d * axis[i] : t * m[i]);
        if (normal)
            for (int i = 0; i < 3; i++)
                normal[i] = first ? m[i] : axis[i];
        return 1;
    }
    inv = 1.0f / len;
    for (int i = 0; i < 3; i++)
        n[i] *= inv;
    float d = fabsf(dot(rc, n)), dd = d * d;
    if (rs < dd)
        return 0;
    if (!intersection && !normal)
        return 1;
    float o[3], pin[3], pout[3], w[3];
    cross(o, n, axis);
    cross(v, rc, axis);
    float t = -dot(v, n) * inv;
    inv = 1.0f / sqrtf(dot(o, o));
    for (int i = 0; i < 3; i++)
        o[i] *= inv;
    float s = fabs(sqrt(rs - dd) / dot(dir, o));
    for (int i = 0; i < 3; i++) {
        pin[i] = origin[i] + (t - s) * dir[i];
        pout[i] = origin[i] + (t + s) * dir[i];
    }
    sub(v, pin, p1);
    sub(w, pout, p1);
    if (dot(v, axis) > 0 && dot(w, axis) > 0)
        return 0;
    sub(v, pin, p0);
    sub(w, pout, p0);
    float din = dot(v, axis);
    if (din < 0 && dot(w, axis) < 0)
        return 0;
    if (intersection)
        for (int i = 0; i < 3; i++)
            intersection[i] = pin[i];
    // Preserve the matched routine's subtraction order and unscaled normal.
    if (normal)
        for (int i = 0; i < 3; i++)
            normal[i] = pin[i] - (p0[i] - din * axis[i]);
    return 1;
}

// Keep double intermediates for the original segment region tests and quadratic.
static float magnitude(float x) {
    return x >= 0 ? x : -x;
}
float dfs_HitTestDistanceLineSegmentToLineSegmentSquared(const float p0[3], const float p1[3],
                                                         const float q0[3], const float q1[3],
                                                         float segP0[3], float segP1[3]) {
    float diff[3];
    float d0[3];
    float d1[3];
    float a00, a01, a11, b0, b1, c, det, s, t, sqr, tmp;

    diff[0] = p0[0] - q0[0];
    diff[1] = p0[1] - q0[1];
    diff[2] = p0[2] - q0[2];
    d0[0] = p1[0] - p0[0];
    d0[1] = p1[1] - p0[1];
    d0[2] = p1[2] - p0[2];
    d1[0] = q1[0] - q0[0];
    d1[1] = q1[1] - q0[1];
    d1[2] = q1[2] - q0[2];
    a00 = d0[0] * d0[0] + d0[1] * d0[1] + d0[2] * d0[2];
    a01 = -(d0[0] * d1[0] + d0[1] * d1[1] + d0[2] * d1[2]);
    a11 = d1[0] * d1[0] + d1[1] * d1[1] + d1[2] * d1[2];
    b0 = diff[0] * d0[0] + diff[1] * d0[1] + diff[2] * d0[2];
    c = diff[0] * diff[0] + diff[1] * diff[1] + diff[2] * diff[2];
    det = magnitude(a00 * a11 - a01 * a01);

    if (det >= 1e-05) {
        b1 = -(diff[0] * d1[0] + diff[1] * d1[1] + diff[2] * d1[2]);
        s = a01 * b1 - a11 * b0;
        t = a01 * b0 - a00 * b1;
        if (s >= 0.0) {
            if (s <= det) {
                if (t >= 0.0) {
                    if (t <= det) {
                        /* region 0 */
                        float inv = 1.0 / det;

                        s *= inv;
                        t *= inv;
                        sqr = s * (a00 * s + a01 * t + 2.0 * b0) +
                              t * (a01 * s + a11 * t + 2.0 * b1) + c;
                    } else {
                        /* region 3 */
                        t = 1.0f;
                        tmp = a01 + b0;
                        if (tmp >= 0.0) {
                            s = 0.0f;
                            sqr = a11 + 2.0 * b1 + c;
                        } else if (-tmp >= a00) {
                            s = 1.0f;
                            sqr = a00 + a11 + c + 2.0 * (b1 + tmp);
                        } else {
                            s = -tmp / a00;
                            sqr = tmp * s + a11 + 2.0 * b1 + c;
                        }
                    }
                } else {
                    /* region 7 */
                    t = 0.0f;
                    if (b0 >= 0.0) {
                        s = 0.0f;
                        sqr = c;
                    } else if (-b0 >= a00) {
                        s = 1.0f;
                        sqr = a00 + 2.0 * b0 + c;
                    } else {
                        s = -b0 / a00;
                        sqr = b0 * s + c;
                    }
                }
            } else {
                if (t >= 0.0) {
                    if (t <= det) {
                        /* region 1 */
                        s = 1.0f;
                        tmp = a01 + b1;
                        if (tmp >= 0.0) {
                            t = 0.0f;
                            sqr = a00 + 2.0 * b0 + c;
                        } else if (-tmp >= a11) {
                            t = 1.0f;
                            sqr = a00 + a11 + c + 2.0 * (b0 + tmp);
                        } else {
                            t = -tmp / a11;
                            sqr = tmp * t + a00 + 2.0 * b0 + c;
                        }
                    } else {
                        /* region 2 */
                        tmp = a01 + b0;
                        if (-tmp <= a00) {
                            t = 1.0f;
                            if (tmp >= 0.0) {
                                s = 0.0f;
                                sqr = a11 + 2.0 * b1 + c;
                            } else {
                                s = -tmp / a00;
                                sqr = tmp * s + a11 + 2.0 * b1 + c;
                            }
                        } else {
                            s = 1.0f;
                            tmp = a01 + b1;
                            if (tmp >= 0.0) {
                                t = 0.0f;
                                sqr = a00 + 2.0 * b0 + c;
                            } else if (-tmp >= a11) {
                                t = 1.0f;
                                sqr = a00 + a11 + c + 2.0 * (b0 + tmp);
                            } else {
                                t = -tmp / a11;
                                sqr = tmp * t + a00 + 2.0 * b0 + c;
                            }
                        }
                    }
                } else {
                    /* region 8 */
                    if (-b0 < a00) {
                        t = 0.0f;
                        if (b0 >= 0.0) {
                            s = 0.0f;
                            sqr = c;
                        } else {
                            s = -b0 / a00;
                            sqr = b0 * s + c;
                        }
                    } else {
                        s = 1.0f;
                        tmp = a01 + b1;
                        if (tmp >= 0.0) {
                            t = 0.0f;
                            sqr = a00 + 2.0 * b0 + c;
                        } else if (-tmp >= a11) {
                            t = 1.0f;
                            sqr = a00 + a11 + c + 2.0 * (b0 + tmp);
                        } else {
                            t = -tmp / a11;
                            sqr = tmp * t + a00 + 2.0 * b0 + c;
                        }
                    }
                }
            }
        } else {
            if (t >= 0.0) {
                if (t <= det) {
                    /* region 5 */
                    s = 0.0f;
                    if (b1 >= 0.0) {
                        t = 0.0f;
                        sqr = c;
                    } else if (-b1 >= a11) {
                        t = 1.0f;
                        sqr = a11 + 2.0 * b1 + c;
                    } else {
                        t = -b1 / a11;
                        sqr = b1 * t + c;
                    }
                } else {
                    /* region 4 */
                    tmp = a01 + b0;
                    if (tmp < 0.0) {
                        t = 1.0f;
                        if (-tmp >= a00) {
                            s = 1.0f;
                            sqr = a00 + a11 + c + 2.0 * (b1 + tmp);
                        } else {
                            s = -tmp / a00;
                            sqr = tmp * s + a11 + 2.0 * b1 + c;
                        }
                    } else {
                        s = 0.0f;
                        if (b1 >= 0.0) {
                            t = 0.0f;
                            sqr = c;
                        } else if (-b1 >= a11) {
                            t = 1.0f;
                            sqr = a11 + 2.0 * b1 + c;
                        } else {
                            t = -b1 / a11;
                            sqr = b1 * t + c;
                        }
                    }
                }
            } else {
                /* region 6 */
                if (b0 < 0.0) {
                    t = 0.0f;
                    if (-b0 >= a00) {
                        s = 1.0f;
                        sqr = a00 + 2.0 * b0 + c;
                    } else {
                        s = -b0 / a00;
                        sqr = b0 * s + c;
                    }
                } else {
                    s = 0.0f;
                    if (b1 >= 0.0) {
                        t = 0.0f;
                        sqr = c;
                    } else if (-b1 >= a11) {
                        t = 1.0f;
                        sqr = a11 + 2.0 * b1 + c;
                    } else {
                        t = -b1 / a11;
                        sqr = b1 * t + c;
                    }
                }
            }
        }
    } else {
        /* parallel segments */
        if (a01 > 0.0) {
            if (b0 >= 0.0) {
                t = 0.0f;
                s = 0.0f;
                sqr = c;
            } else if (-b0 <= a00) {
                t = 0.0f;
                s = -b0 / a00;
                sqr = b0 * s + c;
            } else {
                b1 = -(diff[0] * d1[0] + diff[1] * d1[1] + diff[2] * d1[2]);
                tmp = a00 + b0;
                s = 1.0f;
                if (-tmp >= a01) {
                    t = 1.0f;
                    sqr = a00 + a11 + c + 2.0 * (a01 + b0 + b1);
                } else {
                    t = -tmp / a01;
                    sqr = a00 + 2.0 * b0 + c + t * (a11 * t + 2.0 * (a01 + b1));
                }
            }
        } else {
            if (-b0 >= a00) {
                t = 0.0f;
                s = 1.0f;
                sqr = a00 + 2.0 * b0 + c;
            } else if (b0 <= 0.0) {
                s = -b0 / a00;
                t = 0.0f;
                sqr = b0 * s + c;
            } else {
                b1 = -(diff[0] * d1[0] + diff[1] * d1[1] + diff[2] * d1[2]);
                s = 0.0f;
                if (b0 >= -a01) {
                    t = 1.0f;
                    sqr = a11 + 2.0 * b1 + c;
                } else {
                    t = -b0 / a01;
                    sqr = c + t * (2.0 * b1 + a11 * t);
                }
            }
        }
    }
    if (segP0) {
        segP0[0] = p0[0] + s * d0[0];
        segP0[1] = p0[1] + s * d0[1];
        segP0[2] = p0[2] + s * d0[2];
    }
    if (segP1) {
        segP1[0] = q0[0] + t * d1[0];
        segP1[1] = q0[1] + t * d1[1];
        segP1[2] = q0[2] + t * d1[2];
    }
    return magnitude(sqr);
}
