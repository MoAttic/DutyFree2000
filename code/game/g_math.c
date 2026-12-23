// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
// Portable forms of matched Decomp utility and object helpers.
#include "g_math.h"
#include "g_bytes.h"
#include "g_util.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/** Index of the fourth matrix component and of the last quaternion component. */
enum { kMatrixW = 3, kQuatLast = 3, kQuatSize = 4 };

/** The byte size of one sort item and the sorting key stride in words. */
enum { kSortItemBytes = 8 };

/** The float bit layout the euler scale works on. */
enum { kFloatExponentShift = 23, kFloatExponentMask = 255, kFloatExponentBias = 127 };

/** The float sign bit, the magnitude bits and the exponent boost of the euler scale. */
static const uint32_t kFloatSignBit = 0x80000000u;
static const uint32_t kFloatMagnitudeBits = 0x7fffffffu;
static const uint32_t kEulerExponentBoost = 128u;

/** Pi, the degrees of a half turn and of the guest's normal field of view. */
static const float kGuestPi = 3.14159265f;
static const float kHalfTurnDegrees = 180.0f;
static const float kGuestFovDegrees = 60.0f;

/** A quarter turn in radians, as the guest stores it. */
static const float kQuarterTurnRadians = 1.57079637f;

/** Builds a look matrix from an eye position, a view direction and an up vector. */
void dfs_matrixLook(float m[MathMatrixSize][MathMatrixSize], const LookSpec *look) {
    float px = look->position[0], py = look->position[1], pz = look->position[2];
    float dx = look->direction[0], dy = look->direction[1], dz = look->direction[2];
    float ux = look->up[0], uy = look->up[1], uz = look->up[2];
    float right[MathVectorSize];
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
    m[0][kMatrixW] = 0.0f;
    m[1][kMatrixW] = 0.0f;
    m[2][kMatrixW] = 0.0f;
    m[kMatrixW][kMatrixW] = 1.0f;
    m[1][0] = right[1];
    m[2][0] = right[2];
    m[0][1] = ux;
    m[1][1] = uy;
    m[2][1] = uz;
    m[0][2] = dx;
    m[1][2] = dy;
    m[2][2] = dz;
    m[kMatrixW][0] = -(px * right[0] + py * right[1] + pz * right[2]);
    m[kMatrixW][1] = -(px * ux + py * uy + pz * uz);
    m[kMatrixW][2] = -(px * dx + py * dy + pz * dz);
}

/** Builds a look matrix from an eye, a target and an up vector. */
void dfs_matrixLookAt(float m[MathMatrixSize][MathMatrixSize], float eye[MathVectorSize],
                      float target[MathVectorSize], float up[MathVectorSize]) {
    const LookSpec look = {
        {eye[0], eye[1], eye[2]},
        {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]},
        {up[0], up[1], up[2]},
    };
    dfs_matrixLook(m, &look);
}

/** Builds the quaternion of a rotation about one axis from its cosine and sine. */
void dfs_axisQuaternion(float *q, unsigned axis, float cosine, float sine) {
    q[0] = cosine;
    for (unsigned i = 1; i <= kQuatLast; i++) {
        q[i] = axis == i ? sine : 0.0f;
    }
}

/** Scales a vector to unit length by dividing with a guarded ratio. */
void dfs_v3Normalize(float *dst, const float *src) {
    float length = sqrtf(src[0] * src[0] + src[1] * src[1] + src[2] * src[2]);
    for (int i = 0; i < MathVectorSize; i++) {
        dst[i] = util_ratio(src[i], length);
    }
}

/** Scales a vector to unit length by multiplying with a guarded reciprocal. */
void dfs_v3NormalizeFaster(float *dst, const float *src) {
    float inv = util_normalScale(sqrtf(src[0] * src[0] + src[1] * src[1] + src[2] * src[2]));
    for (int i = 0; i < MathVectorSize; i++) {
        dst[i] = src[i] * inv;
    }
}

/** Writes the guest addresses of the sort items in descending key order. SortItem is a signed key
 * and a padding word. Preserve guest pointer aliases. */
void dfs_bubbleSort(const int32_t *items, uint32_t *out, int n, uint32_t base) {
    if (n <= 0) {
        return;
    }
    unsigned char *used = calloc((size_t)n, 1);
    if (!used) {
        abort();
    }
    for (int i = 0; i < n; i++) {
        int best = 0, max = INT32_MIN;
        for (int j = 0; j < n; j++) {
            const int32_t key = items[(size_t)2 * (size_t)j];
            if (!used[j] && key > max) {
                max = key;
                best = j;
            }
        }
        out[i] = base + (unsigned)kSortItemBytes * (unsigned)best;
        used[best] = 1;
    }
    free(used);
}

/** Builds the matrix of a rotation about one axis using the guest sine and cosine. */
void dfs_matrixAxis(GuestTrig trig, float m[MathMatrixSize][MathMatrixSize], unsigned axis,
                    float angle) {
    unsigned i = (axis + 1) % MathVectorSize, j = (axis + 2) % MathVectorSize;
    util_matrixScaleSet(m, 1, 1, 1);
    float s = trig.call(trig.context, trig.sine, angle);
    float c = trig.call(trig.context, trig.cosine, angle);
    m[i][j] = s;
    m[j][i] = -s;
    m[i][i] = m[j][j] = c;
}

/** Builds the matrix of a rotation about the Z, then X, then Y axes. */
void dfs_matrixRotZXY(GuestTrig trig, float m[MathMatrixSize][MathMatrixSize], float rx, float ry,
                      float rz) {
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
    m[0][kMatrixW] = 0.0f;
    m[1][0] = (-sz) * cy + cz * sxsy;
    m[1][1] = cz * cx;
    m[1][2] = sz * sy + cz * sxcy;
    m[1][kMatrixW] = 0.0f;
    m[2][0] = cx * sy;
    m[2][1] = -sx;
    m[2][2] = cx * cy;
    m[2][kMatrixW] = 0.0f;
    m[kMatrixW][0] = 0.0f;
    m[kMatrixW][1] = 0.0f;
    m[kMatrixW][2] = 0.0f;
    m[kMatrixW][kMatrixW] = 1.0f;
}

static _Atomic float view_scale = 1.0f;
static _Atomic int view_fov = 0;

/** Sets the widescreen aspect scale and the field of view override within their bounds. */
void dfs_viewSet(float aspect_scale, int fov_degrees) {
    if (!(aspect_scale >= 1.0f)) {
        aspect_scale = 1.0f;
    }
    if (aspect_scale > DFS_VIEW_MAX_SCALE) {
        aspect_scale = DFS_VIEW_MAX_SCALE;
    }
    if (fov_degrees > 0) {
        if (fov_degrees < DFS_VIEW_MIN_FOV) {
            fov_degrees = DFS_VIEW_MIN_FOV;
        }
        if (fov_degrees > DFS_VIEW_MAX_FOV) {
            fov_degrees = DFS_VIEW_MAX_FOV;
        }
    } else {
        fov_degrees = 0;
    }
    view_scale = aspect_scale;
    view_fov = fov_degrees;
}

/** Gives the widescreen aspect scale that is currently set. */
float dfs_viewAspectScale(void) {
    return view_scale;
}

/** Gives the field of view override in degrees, zero when none is set. */
int dfs_viewFovOverride(void) {
    return view_fov;
}

/** Gives the field of view in degrees for what the game asked for under the override. */
float dfs_viewFov(float guest_degrees) {
    int fov = view_fov;
    if (fov <= 0) {
        return guest_degrees;
    }
    if (!(guest_degrees > 0.0f)) {
        return (float)fov;
    }
    // Proportional to the 60 degrees of the normal view, so a sniper scope or weapon zoom keeps its
    // ratio.
    float scaled = guest_degrees * (float)fov / kGuestFovDegrees;
    if (scaled < (float)DFS_VIEW_MIN_FOV) {
        scaled = (float)DFS_VIEW_MIN_FOV;
    }
    if (scaled > (float)DFS_VIEW_MAX_FOV) {
        scaled = (float)DFS_VIEW_MAX_FOV;
    }
    return scaled;
}

/** Widens a horizontal tangent once for the current aspect scale. */
float dfs_viewTanX(float tan_x, float last[2]) {
    const float scale = view_scale;
    if (tan_x == last[0] && scale == last[1]) {
        return tan_x;
    }
    last[0] = tan_x * scale;
    last[1] = scale;
    return last[0];
}

/** Builds a perspective matrix with the widescreen scale and field of view override applied. */
void dfs_matrixPerspective(GuestTrig trig, float m[MathMatrixSize][MathMatrixSize],
                           const PerspectiveSpec *spec) {
    float aspect = spec->aspect * view_scale;
    float fovy = spec->fovy;
    float near = spec->near, far = spec->far;
    if (view_fov > 0) {
        fovy = dfs_viewFov(fovy * kHalfTurnDegrees / kGuestPi) * kGuestPi / kHalfTurnDegrees;
    }
    float half = fovy * 0.5f;
    float df = far - near;
    float cot = util_ratio(trig.call(trig.context, trig.cosine, half),
                           trig.call(trig.context, trig.sine, half));
    m[kMatrixW][kMatrixW] = 0.0f;
    m[2][kMatrixW] = -1.0f;
    m[0][1] = 0.0f;
    m[0][2] = 0.0f;
    m[0][kMatrixW] = 0.0f;
    m[1][0] = 0.0f;
    m[1][1] = cot;
    m[1][2] = 0.0f;
    m[1][kMatrixW] = 0.0f;
    m[2][0] = 0.0f;
    m[2][1] = 0.0f;
    m[kMatrixW][0] = 0.0f;
    m[kMatrixW][1] = 0.0f;
    m[0][0] = util_ratio(cot, aspect);
    m[2][2] = util_ratio(-(near + far), df);
    m[kMatrixW][2] = util_ratio(-(near * far * 2.0f), df);
}

/** Builds the matrix of a rotation in degrees about an arbitrary axis. */
void dfs_matrixroll(GuestTrig trig, float m[MathMatrixSize][MathMatrixSize], const float *axis,
                    float angle) {
    float a = angle * kGuestPi / kHalfTurnDegrees;
    float s = trig.call(trig.context, trig.sine, a);
    float c = trig.call(trig.context, trig.cosine, a);
    float t = 1.0f - c;
    float x = axis[0];
    float y = axis[1];
    float z = axis[2];

    m[kMatrixW][kMatrixW] = 1.0f;
    m[0][0] = t * (x * x) + c;
    m[0][1] = t * x * y - s * z;
    m[0][2] = t * x * z + s * y;
    m[1][0] = t * x * y + s * z;
    m[1][1] = t * (y * y) + c;
    m[1][2] = t * y * z - s * x;
    m[kMatrixW][0] = m[kMatrixW][1] = m[kMatrixW][2] = m[0][kMatrixW] = m[1][kMatrixW] =
        m[2][kMatrixW] = 0.0f;
    m[2][0] = t * x * z - s * y;
    m[2][1] = t * y * z + s * x;
    m[2][2] = t * (z * z) + c;
}

/** Scales a float the way the guest does for the reciprocal of a vanishing square root. At s == 1
 * the guest double reciprocal of sqrt(1 - s*s) converts to 0x7f800000. The EE multiplies by 2^128
 * for that bit pattern. */
static float eulerScale(float value) {
    uint32_t bits;
    bytes_copy(&bits, &value, sizeof bits);
    uint32_t exponent = (bits >> kFloatExponentShift) & kFloatExponentMask;
    if (!exponent) {
        bits &= kFloatSignBit;
    } else if (exponent > kFloatExponentBias) {
        bits |= kFloatMagnitudeBits;
    } else {
        bits += kEulerExponentBoost << kFloatExponentShift;
    }
    bytes_copy(&value, &bits, sizeof value);
    return value;
}

/** Extracts the euler angles of a rotation matrix with the guest arcsine. */
void dfs_matrix2Euler(GuestTrig trig, float m[MathMatrixSize][MathMatrixSize],
                      float euler[MathVectorSize]) {
    float s = -m[1][kMatrixW];
    euler[0] = trig.call(trig.context, trig.arcsine, s);
    if (s == 1.0f) {
        euler[1] = trig.call(trig.context, trig.arcsine, eulerScale(m[2][kMatrixW]));
        euler[2] = trig.call(trig.context, trig.arcsine, eulerScale(m[1][2]));
    } else {
        euler[1] = trig.call(trig.context, trig.arcsine, -m[kMatrixW][2]);
        euler[2] = 0.0f;
    }
}

/** Builds the quaternion of a rotation given as three euler angles. */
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
    q[kQuatLast] = cxcy * sz - sxsy * cz;
}

/** Picks the end quaternion of a slerp, negated when it lies on the far side. */
static void slerpTarget(const QuaternionBlend *blend, float *qt) {
    const float *q1 = blend->q1, *q2 = blend->q2;
    float a[kQuatSize];
    float b[kQuatSize];
    for (int i = 0; i < kQuatSize; ++i) {
        float diff = q1[i] - q2[i], sum = q1[i] + q2[i];
        a[i] = diff * diff;
        b[i] = sum * sum;
    }
    float d = a[0] + a[1] + a[2] + a[kQuatLast], s = b[0] + b[1] + b[2] + b[kQuatLast];
    if (blend->frame ? d < s : d > s) {
        for (int i = 0; i < kQuatSize; ++i) {
            qt[i] = 0.0f - q2[i];
        }
    } else {
        bytes_move(qt, q2, sizeof(float) * kQuatSize);
    }
    if (blend->frame) {
        bytes_copy(blend->frame, qt, sizeof(float) * kQuatSize);
    }
}

/** Blends two quaternions with the guest sine weights for a given cosine of their angle. */
static void slerpBlend(GuestTrig trig, const QuaternionBlend *blend, const float *qt, float cosom) {
    const float *q1 = blend->q1;
    float t = blend->t, s1, s2;
    if (1.0f + cosom > FLT_EPSILON) {
        if (1.0f - cosom > FLT_EPSILON) {
            float omega = trig.call(trig.context, trig.arccosine, cosom);
            float sinom = trig.call(trig.context, trig.sine, omega);
            s1 = trig.call(trig.context, trig.sine, (1.0f - t) * omega / sinom);
            s2 = trig.call(trig.context, trig.sine, t * omega) / sinom;
        } else {
            s1 = 1.0f - t;
            s2 = t;
        }
        for (int i = 0; i < kQuatSize; ++i) {
            blend->out[i] = s1 * q1[i] + s2 * qt[i];
        }
    } else {
        s1 = trig.call(trig.context, trig.sine, (1.0f - t) * kQuarterTurnRadians);
        s2 = trig.call(trig.context, trig.sine, t * kQuarterTurnRadians);
        for (int i = 0; i < kQuatSize; ++i) {
            blend->out[i] = s1 * q1[i] - s2 * qt[i];
        }
    }
}

/** Interpolates between two quaternions, keeping the guest frame copy when one is given. */
static void slerp(GuestTrig trig, const QuaternionBlend *blend) {
    float qt[kQuatSize];
    const float *q1 = blend->q1;
    if (blend->t == 0.0f) {
        bytes_move(blend->out, q1, sizeof qt);
        return;
    }
    if (blend->t == 1.0f) {
        bytes_move(blend->out, blend->frame ? blend->frame : blend->q2, sizeof qt);
        return;
    }
    slerpTarget(blend, qt);
    float cosom = q1[0] * qt[0] + q1[1] * qt[1] + q1[2] * qt[2] + q1[kQuatLast] * qt[kQuatLast];
    slerpBlend(trig, blend, qt, cosom);
}

/** Interpolates between two quaternions without a guest frame copy. */
void dfs_quaternionSlerp(GuestTrig trig, const float *q1, const float *q2, float *out, float t) {
    const QuaternionBlend blend = {q1, q2, out, t, NULL};
    slerp(trig, &blend);
}

/** Interpolates between two quaternions and keeps the guest frame copy of the end rotation. */
void dfs_quaternionSlerp2(GuestTrig trig, const QuaternionBlend *blend) {
    slerp(trig, blend);
}
