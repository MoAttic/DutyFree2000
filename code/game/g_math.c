// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
// Portable forms of matched Decomp utility and object helpers.
#include "g_math.h"
#include "g_util.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void dfs_matrixLook(float m[4][4], float px, float py, float pz, float dx, float dy, float dz,
                    float ux, float uy, float uz) {
    float right[3];
    float scale = -util_normalScale(sqrtf(dx * dx + dy * dy + dz * dz));
    dx *= scale;
    dy *= scale;
    dz *= scale;
    right[0] = uy * dz - uz * dy;
    right[1] = uz * dx - ux * dz;
    right[2] = ux * dy - uy * dx;
    scale =
        util_normalScale(sqrtf(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]));
    right[0] *= scale;
    right[1] *= scale;
    right[2] *= scale;
    ux = dy * right[2] - dz * right[1];
    uy = dz * right[0] - dx * right[2];
    uz = dx * right[1] - dy * right[0];
    {
        float len = sqrtf(ux * ux + uy * uy + uz * uz);
        scale = util_normalScale(len);
    }
    ux *= scale;
    uy *= scale;
    uz *= scale;
    m[0][0] = right[0];
    m[0][3] = 0.0f;
    m[1][3] = 0.0f;
    m[2][3] = 0.0f;
    m[3][3] = 1.0f;
    m[1][0] = right[1];
    m[2][0] = right[2];
    m[0][1] = ux;
    m[1][1] = uy;
    m[2][1] = uz;
    m[0][2] = dx;
    m[1][2] = dy;
    m[2][2] = dz;
    m[3][0] = -(px * right[0] + py * right[1] + pz * right[2]);
    m[3][1] = -(px * ux + py * uy + pz * uz);
    m[3][2] = -(px * dx + py * dy + pz * dz);
}

void dfs_matrixLookAt(float m[4][4], float eye[3], float target[3], float up[3]) {
    dfs_matrixLook(m, eye[0], eye[1], eye[2], target[0] - eye[0], target[1] - eye[1],
                   target[2] - eye[2], up[0], up[1], up[2]);
}

void dfs_axisQuaternion(float *q, unsigned axis, float cosine, float sine) {
    q[0] = cosine;
    for (unsigned i = 1; i <= 3; i++)
        q[i] = axis == i ? sine : 0.0f;
}
void dfs_v3Normalize(float *dst, const float *src) {
    float length = sqrtf(src[0] * src[0] + src[1] * src[1] + src[2] * src[2]);
    for (int i = 0; i < 3; i++)
        dst[i] = util_ratio(src[i], length);
}
void dfs_v3NormalizeFaster(float *dst, const float *src) {
    float inv = util_normalScale(sqrtf(src[0] * src[0] + src[1] * src[1] + src[2] * src[2]));
    for (int i = 0; i < 3; i++)
        dst[i] = src[i] * inv;
}

// SortItem is a signed key and a padding word. Preserve guest pointer aliases.
void dfs_bubbleSort(const int32_t *items, uint32_t *out, int n, uint32_t base) {
    if (n <= 0)
        return;
    unsigned char *used = calloc(n, 1);
    if (!used)
        abort();
    for (int i = 0; i < n; i++) {
        int best = 0, max = INT32_MIN;
        for (int j = 0; j < n; j++) {
            if (!used[j] && items[2 * j] > max) {
                max = items[2 * j];
                best = j;
            }
        }
        out[i] = base + 8u * best;
        used[best] = 1;
    }
    free(used);
}

void dfs_matrixAxis(GuestTrig trig, float m[4][4], unsigned axis, float angle) {
    unsigned i = (axis + 1) % 3, j = (axis + 2) % 3;
    util_matrixScaleSet(m, 1, 1, 1);
    float s = trig.call(trig.context, trig.sine, angle);
    float c = trig.call(trig.context, trig.cosine, angle);
    m[i][j] = s;
    m[j][i] = -s;
    m[i][i] = m[j][j] = c;
}

void dfs_matrixRotZXY(GuestTrig trig, float m[4][4], float rx, float ry, float rz) {
    float sx = trig.call(trig.context, trig.sine, rx);
    float cx = trig.call(trig.context, trig.cosine, rx);
    float sy = trig.call(trig.context, trig.sine, ry);
    float cy = trig.call(trig.context, trig.cosine, ry);
    float sz = trig.call(trig.context, trig.sine, rz);
    float cz = trig.call(trig.context, trig.cosine, rz);
    float sxsy = sx * sy;
    float sxcy = sx * cy;
    m[0][0] = cz * cy + sz * sxsy;
    m[0][1] = sz * cx;
    m[0][2] = cz * (-sy) + sz * sxcy;
    m[0][3] = 0.0f;
    m[1][0] = (-sz) * cy + cz * sxsy;
    m[1][1] = cz * cx;
    m[1][2] = sz * sy + cz * sxcy;
    m[1][3] = 0.0f;
    m[2][0] = cx * sy;
    m[2][1] = -sx;
    m[2][2] = cx * cy;
    m[2][3] = 0.0f;
    m[3][0] = 0.0f;
    m[3][1] = 0.0f;
    m[3][2] = 0.0f;
    m[3][3] = 1.0f;
}

static _Atomic float view_scale = 1.0f;
static _Atomic int view_fov = 0;

void dfs_viewSet(float aspect_scale, int fov_degrees) {
    if (!(aspect_scale >= 1.0f))
        aspect_scale = 1.0f;
    if (aspect_scale > DFS_VIEW_MAX_SCALE)
        aspect_scale = DFS_VIEW_MAX_SCALE;
    if (fov_degrees > 0) {
        if (fov_degrees < DFS_VIEW_MIN_FOV)
            fov_degrees = DFS_VIEW_MIN_FOV;
        if (fov_degrees > DFS_VIEW_MAX_FOV)
            fov_degrees = DFS_VIEW_MAX_FOV;
    } else {
        fov_degrees = 0;
    }
    view_scale = aspect_scale;
    view_fov = fov_degrees;
}

float dfs_viewAspectScale(void) {
    return view_scale;
}

int dfs_viewFovOverride(void) {
    return view_fov;
}

float dfs_viewFov(float guest_degrees) {
    int fov = view_fov;
    if (fov <= 0)
        return guest_degrees;
    if (!(guest_degrees > 0.0f))
        return (float)fov;
    // Proportional to the 60 degrees of the normal view, so a sniper scope or weapon zoom keeps its
    // ratio.
    float scaled = guest_degrees * (float)fov / 60.0f;
    if (scaled < (float)DFS_VIEW_MIN_FOV)
        scaled = (float)DFS_VIEW_MIN_FOV;
    if (scaled > (float)DFS_VIEW_MAX_FOV)
        scaled = (float)DFS_VIEW_MAX_FOV;
    return scaled;
}

float dfs_viewTanX(float tan_x, float last[2]) {
    const float scale = view_scale;
    if (tan_x == last[0] && scale == last[1])
        return tan_x;
    last[0] = tan_x * scale;
    last[1] = scale;
    return last[0];
}

void dfs_matrixPerspective(GuestTrig trig, float m[4][4], float aspect, float fovy, float near,
                           float far) {
    aspect *= view_scale;
    if (view_fov > 0)
        fovy = dfs_viewFov(fovy * 180.0f / 3.14159265f) * 3.14159265f / 180.0f;
    float half = fovy * 0.5f;
    float df = far - near;
    float cot = util_ratio(trig.call(trig.context, trig.cosine, half),
                           trig.call(trig.context, trig.sine, half));
    m[3][3] = 0.0f;
    m[2][3] = -1.0f;
    m[0][1] = 0.0f;
    m[0][2] = 0.0f;
    m[0][3] = 0.0f;
    m[1][0] = 0.0f;
    m[1][1] = cot;
    m[1][2] = 0.0f;
    m[1][3] = 0.0f;
    m[2][0] = 0.0f;
    m[2][1] = 0.0f;
    m[3][0] = 0.0f;
    m[3][1] = 0.0f;
    m[0][0] = util_ratio(cot, aspect);
    m[2][2] = util_ratio(-(near + far), df);
    m[3][2] = util_ratio(-(near * far * 2.0f), df);
}

void dfs_matrixroll(GuestTrig trig, float m[4][4], const float *axis, float angle) {
    float a = angle * 3.14159265f / 180.0f;
    float s = trig.call(trig.context, trig.sine, a);
    float c = trig.call(trig.context, trig.cosine, a);
    float t = 1.0f - c;
    float x = axis[0];
    float y = axis[1];
    float z = axis[2];

    m[3][3] = 1.0f;
    m[0][0] = t * (x * x) + c;
    m[0][1] = t * x * y - s * z;
    m[0][2] = t * x * z + s * y;
    m[1][0] = t * x * y + s * z;
    m[1][1] = t * (y * y) + c;
    m[1][2] = t * y * z - s * x;
    m[3][0] = m[3][1] = m[3][2] = m[0][3] = m[1][3] = m[2][3] = 0.0f;
    m[2][0] = t * x * z - s * y;
    m[2][1] = t * y * z + s * x;
    m[2][2] = t * (z * z) + c;
}

// At s == 1 the guest double reciprocal of sqrt(1 - s*s) converts
// to 0x7f800000. The EE multiplies by 2^128 for that bit pattern.
static float eulerScale(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    uint32_t exponent = (bits >> 23) & 255;
    if (!exponent)
        bits &= 0x80000000u;
    else if (exponent > 127)
        bits |= 0x7fffffffu;
    else
        bits += 128u << 23;
    memcpy(&value, &bits, sizeof value);
    return value;
}

void dfs_matrix2Euler(GuestTrig trig, float m[4][4], float euler[3]) {
    float s = -m[1][3];
    euler[0] = trig.call(trig.context, trig.arcsine, s);
    if (s == 1.0f) {
        euler[1] = trig.call(trig.context, trig.arcsine, eulerScale(m[2][3]));
        euler[2] = trig.call(trig.context, trig.arcsine, eulerScale(m[1][2]));
    } else {
        euler[1] = trig.call(trig.context, trig.arcsine, -m[3][2]);
        euler[2] = 0.0f;
    }
}

void dfs_rot2fquat(GuestTrig trig, const float *rot, float *q) {
    float x = rot[0] * 0.5f;
    float y = rot[1] * 0.5f;
    float z = rot[2] * 0.5f;
    float sx = trig.call(trig.context, trig.sine, x), cx = trig.call(trig.context, trig.cosine, x);
    float sy = trig.call(trig.context, trig.sine, y), cy = trig.call(trig.context, trig.cosine, y);
    float sz = trig.call(trig.context, trig.sine, z), cz = trig.call(trig.context, trig.cosine, z);
    float cxcy = cx * cy;
    float cxsy = cx * sy;
    float sxcy = sx * cy;
    float sxsy = sx * sy;
    q[0] = cxcy * cz + sxsy * sz;
    q[1] = sxcy * cz - cxsy * sz;
    q[2] = cxsy * cz + sxcy * sz;
    q[3] = cxcy * sz - sxsy * cz;
}

static void slerp(GuestTrig trig, const float *q1, const float *q2, float *out, float t,
                  float *frame) {
    float qt[4];
    float a[4];
    float b[4];
    float cosom, omega, sinom, s1, s2;
    if (t == 0.0f) {
        memmove(out, q1, sizeof qt);
        return;
    }
    if (t == 1.0f) {
        memmove(out, frame ? frame : q2, sizeof qt);
        return;
    }
    for (int i = 0; i < 4; ++i) {
        float diff = q1[i] - q2[i], sum = q1[i] + q2[i];
        a[i] = diff * diff;
        b[i] = sum * sum;
    }
    float d = a[0] + a[1] + a[2] + a[3], s = b[0] + b[1] + b[2] + b[3];
    if (frame ? d < s : d > s) {
        for (int i = 0; i < 4; ++i)
            qt[i] = 0.0f - q2[i];
    } else {
        memmove(qt, q2, sizeof qt);
    }
    if (frame)
        memcpy(frame, qt, sizeof qt);
    cosom = q1[0] * qt[0] + q1[1] * qt[1] + q1[2] * qt[2] + q1[3] * qt[3];
    if (1.0f + cosom > FLT_EPSILON) {
        if (1.0f - cosom > FLT_EPSILON) {
            omega = trig.call(trig.context, trig.arccosine, cosom);
            sinom = trig.call(trig.context, trig.sine, omega);
            s1 = trig.call(trig.context, trig.sine, (1.0f - t) * omega / sinom);
            s2 = trig.call(trig.context, trig.sine, t * omega) / sinom;
        } else {
            s1 = 1.0f - t;
            s2 = t;
        }
        for (int i = 0; i < 4; ++i)
            out[i] = s1 * q1[i] + s2 * qt[i];
    } else {
        s1 = trig.call(trig.context, trig.sine, (1.0f - t) * 1.57079637f);
        s2 = trig.call(trig.context, trig.sine, t * 1.57079637f);
        for (int i = 0; i < 4; ++i)
            out[i] = s1 * q1[i] - s2 * qt[i];
    }
}

void dfs_quaternionSlerp(GuestTrig trig, const float *q1, const float *q2, float *out, float t) {
    slerp(trig, q1, q2, out, t, NULL);
}

void dfs_quaternionSlerp2(GuestTrig trig, const float *q1, const float *q2, float *out, float t,
                          float *frame) {
    slerp(trig, q1, q2, out, t, frame);
}
