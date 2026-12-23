// SPDX-License-Identifier: GPL-3.0-or-later
// Portable forms of matched Decomp util functions.
#include "g_util.h"
#include "g_bytes.h"
#include "g_rng.h"
#include <math.h>
#include <string.h>

/** The index of the translation row and the last column of a matrix, and of the last quaternion
 * component. */
enum { kMatrixW = 3, kQuatW = 3 };

/** The bits and the mask of one byte, as the checksum table walks it. */
enum { kByteBits = 8, kByteMask = 255 };

/** The signed 32 bit range as a float, two to the thirty first power. */
static const float kInt32Limit = 0x1p31f;

/** The bit patterns an EE division by zero saturates to, positive and negative. */
static const uint32_t kSaturatedPositive = 0x7fffffffu;
static const uint32_t kSaturatedNegative = 0xffffffffu;

/** The byte size of one guest matrix. */
static const size_t kMatrixBytes = sizeof(float) * MathMatrixSize * MathMatrixSize;

// EE CVT.S.W drops low bits. Generated CVT.W.S follows the host rounding mode.
/** Converts a signed word to a float the way the EE does, dropping the low bits. */
float util_cvtSW(int32_t x) {
    float f = (float)x;
    return fabs((double)f) > fabs((double)x) ? nextafterf(f, 0) : f;
}

/** Converts a float to a signed word, giving the minimum when it is out of range. */
int32_t util_cvtWS(float x) {
    x = nearbyintf(x);
    return x >= -kInt32Limit && x < kInt32Limit ? (int32_t)x : INT32_MIN;
}

/** Computes the checksum of a byte range with a lookup table. */
uint32_t util_crcCalc(const uint8_t *data, uint32_t len, const uint32_t *table) {
    uint32_t crc = UINT32_MAX;
    for (uint32_t i = 0; i < len; ++i) {
        crc = table[(crc ^ data[i]) & kByteMask] ^ (crc >> kByteBits);
    }
    return ~crc;
}

/** Tells whether the checksum of a byte range matches the expected one. */
int util_crcCheck(const uint8_t *data, uint32_t len, const uint32_t *table, uint32_t expected) {
    return util_crcCalc(data, len, table) == expected;
}

/** Gives the exponent of the smallest power of two that holds the number. */
unsigned util_PowerOf2(unsigned n) {
    unsigned r = 0;
    for (--n; n; n >>= 1) {
        ++r;
    }
    return r;
}

// The generator lives in g_rng.c, the one seam a test pins to replay a run.
/** Draws the next random value without counting the draw. */
uint32_t util_newrnd2(uint64_t *seed) {
    return game_rng_step(seed);
}

/** Draws the next random value and counts the draw. */
uint32_t util_newrnd(uint64_t *seed, uint32_t *count) {
    ++*count;
    return util_newrnd2(seed);
}

/** Seeds the random generator and restarts the count of draws. */
void util_newrndseed(uint64_t *seed, uint32_t *count, uint32_t value) {
    game_rng_seed(seed, count, value);
}

/** Builds a scale matrix from three factors. */
void util_matrixScaleSet(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z) {
    bytes_zero(m, kMatrixBytes);
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
    m[kMatrixW][kMatrixW] = 1;
}

/** Builds a translation matrix from three offsets. */
void util_matrixTrans(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z) {
    util_matrixScaleSet(m, 1, 1, 1);
    util_matrixSetTrans(m, x, y, z);
}

// The matched function ignores the first matrix and interpolation weight.
/** Copies the source matrix to the destination. */
void util_calInbetweenMatrix(float src[MathMatrixSize][MathMatrixSize],
                             float dst[MathMatrixSize][MathMatrixSize]) {
    bytes_move(dst, src, kMatrixBytes);
}

/** Converts the rotation of a matrix to a quaternion. */
void util_matrixToQuaternion(float q[MathQuatSize], float m[MathMatrixSize][MathMatrixSize]) {
    float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0) {
        float root = sqrtf(trace + 1);
        float scale = 0.5f / root;
        q[kQuatW] = root * 0.5f;
        q[0] = (m[1][2] - m[2][1]) * scale;
        q[1] = (m[2][0] - m[0][2]) * scale;
        q[2] = (m[0][1] - m[1][0]) * scale;
    } else {
        int i = m[1][1] > m[0][0] ? 1 : 0;
        if (m[2][2] > m[i][i]) {
            i = 2;
        }
        int j = (i + 1) % MathVectorSize, k = (j + 1) % MathVectorSize;
        float root = sqrtf((m[i][i] - (m[j][j] + m[k][k])) + 1);
        float scale = 0.5f / root;
        float xyz[MathVectorSize];
        xyz[i] = root * 0.5f;
        xyz[j] = (m[i][j] + m[j][i]) * scale;
        xyz[k] = (m[i][k] + m[k][i]) * scale;
        bytes_copy(q, xyz, sizeof xyz);
        q[kQuatW] = (m[j][k] - m[k][j]) * scale;
    }
}

/** Sets the translation row of a matrix. */
void util_matrixSetTrans(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z) {
    m[kMatrixW][0] = x;
    m[kMatrixW][1] = y;
    m[kMatrixW][2] = z;
}

/** Scales the first column of a matrix. */
void util_matrixDoScaleX(float m[MathMatrixSize][MathMatrixSize], float s) {
    m[0][0] *= s;
    m[1][0] *= s;
    m[2][0] *= s;
    m[kMatrixW][0] *= s;
}

// EE division by zero saturates to the signed maximum guest bit pattern.
/** Divides two numbers, giving the saturated guest value for a zero divisor. */
float util_ratio(float numerator, float denominator) {
    if (denominator != 0.0f) {
        return numerator / denominator;
    }
    uint32_t bits =
        signbit(numerator) == signbit(denominator) ? kSaturatedPositive : kSaturatedNegative;
    float value;
    bytes_copy(&value, &bits, sizeof value);
    return value;
}

/** Builds an orthographic projection matrix from the bounds of a view volume. */
void util_matrixOrtho(float m[MathMatrixSize][MathMatrixSize], const OrthoSpec *spec) {
    const float l = spec->left, b = spec->bottom, r = spec->right;
    const float t = spec->top, n = spec->near, f = spec->far;
    m[0][0] = util_ratio(2.0f, r - l);
    m[0][1] = 0.0f;
    m[0][2] = 0.0f;
    m[0][kMatrixW] = 0.0f;
    m[1][0] = 0.0f;
    m[1][1] = util_ratio(2.0f, t - b);
    m[1][2] = 0.0f;
    m[1][kMatrixW] = 0.0f;
    m[2][0] = 0.0f;
    m[2][1] = 0.0f;
    m[2][2] = util_ratio(2.0f, n - f);
    m[2][kMatrixW] = 0.0f;
    m[kMatrixW][0] = util_ratio(r + l, l - r);
    m[kMatrixW][1] = util_ratio(t + b, b - t);
    m[kMatrixW][2] = util_ratio(f + n, n - f);
    m[kMatrixW][kMatrixW] = 1.0f;
}

/** Transforms a point by a matrix in place, translation included. */
void util_matrixVecMul(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]) {
    float tmp[MathVectorSize];
    float *m0 = &m[0][0];
    float *m1 = &m[1][0];
    float *m2 = &m[2][0];
    float *m3 = &m[kMatrixW][0];
    int i;
    for (i = 0; i < MathVectorSize; i++) {
        tmp[i] = v[0] * m0[i] + v[1] * m1[i] + v[2] * m2[i] + m3[i];
    }
    for (i = 0; i < MathVectorSize; i++) {
        v[i] = tmp[i];
    }
}

/** Transforms a point by a matrix into four components, translation included. */
void util_matrixVec3Mul4(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize],
                         float out[MathQuatSize]) {
    int i;
    float *m0 = &m[0][0];
    float *m1 = &m[1][0];
    float *m2 = &m[2][0];
    float *m3 = &m[kMatrixW][0];
    for (i = 0; i < MathQuatSize; i++) {
        out[i] = v[0] * m0[i] + v[1] * m1[i] + v[2] * m2[i] + m3[i];
    }
}

/** Rotates a vector by a matrix in place, without translation. */
void util_matrixVecRot(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]) {
    float tmp[MathVectorSize];
    float *m0 = &m[0][0];
    float *m1 = &m[1][0];
    float *m2 = &m[2][0];
    int i;
    for (i = 0; i < MathVectorSize; i++) {
        tmp[i] = v[0] * m0[i] + v[1] * m1[i] + v[2] * m2[i];
    }
    for (i = 0; i < MathVectorSize; i++) {
        v[i] = tmp[i];
    }
}

/** Adds the translation row of a matrix to a point. */
void util_matrixVecTrans(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]) {
    int i;
    for (i = 0; i < MathVectorSize; i++) {
        v[i] += m[kMatrixW][i];
    }
}

/** Blends two matrices linearly by a weight. */
void util_matrixLerp(float m1[MathMatrixSize][MathMatrixSize],
                     float m2[MathMatrixSize][MathMatrixSize],
                     float out[MathMatrixSize][MathMatrixSize], float t) {
    float s = 1.0f - t;
    for (int i = 0; i < MathMatrixSize; ++i) {
        for (int j = 0; j < MathMatrixSize; ++j) {
            out[i][j] = s * m1[i][j] + t * m2[i][j];
        }
    }
}

/** Converts a quaternion to a rotation matrix. */
void util_quaternionToMatrix(float m[MathMatrixSize][MathMatrixSize], float *q) {
    float s, xs, ys, zs, wx, wy, wz, xx, xy, xz, yy, yz, zz;
    float norm = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[kQuatW] * q[kQuatW];
    // A saturated EE reciprocal times zero stays zero.
    s = norm == 0.0f ? 0.0f : 2.0f / norm;
    xs = q[0] * s;
    ys = q[1] * s;
    zs = q[2] * s;
    wx = q[kQuatW] * xs;
    wy = q[kQuatW] * ys;
    wz = q[kQuatW] * zs;
    xx = q[0] * xs;
    xy = q[0] * ys;
    xz = q[0] * zs;
    yy = q[1] * ys;
    yz = q[1] * zs;
    zz = q[2] * zs;
    m[0][0] = 1.0f - (yy + zz);
    m[0][1] = xy + wz;
    m[0][2] = xz - wy;
    m[1][0] = xy - wz;
    m[1][1] = 1.0f - (xx + zz);
    m[1][2] = yz + wx;
    m[2][0] = xz + wy;
    m[2][1] = yz - wx;
    m[2][2] = 1.0f - (xx + yy);
    m[kMatrixW][kMatrixW] = 1.0f;
    m[kMatrixW][0] = m[kMatrixW][1] = m[kMatrixW][2] = m[0][kMatrixW] = m[1][kMatrixW] =
        m[2][kMatrixW] = 0.0f;
}

/** Blends two quaternions linearly by a weight. */
void util_quaternionLerp(float *q1, float *q2, float *out, float t) {
    float s = 1.0f - t;
    out[0] = s * q1[0] + t * q2[0];
    out[1] = s * q1[1] + t * q2[1];
    out[2] = s * q1[2] + t * q2[2];
    out[kQuatW] = s * q1[kQuatW] + t * q2[kQuatW];
}

/** Multiplies two quaternions. */
void util_quaternionMul(float *out, float *q1, float *q2) {
    out[0] = q1[kQuatW] * q2[0] + q1[0] * q2[kQuatW] + q1[1] * q2[2] - q1[2] * q2[1];
    out[1] = q1[kQuatW] * q2[1] + q1[1] * q2[kQuatW] + q1[2] * q2[0] - q1[0] * q2[2];
    out[2] = q1[kQuatW] * q2[2] + q1[2] * q2[kQuatW] + q1[0] * q2[1] - q1[1] * q2[0];
    out[kQuatW] = q1[kQuatW] * q2[kQuatW] - q1[0] * q2[0] - q1[1] * q2[1] - q1[2] * q2[2];
}

/** Gives the conjugate of a quaternion. */
void util_quaternionInvert(float *out, float *in) {
    out[0] = -in[0];
    out[1] = -in[1];
    out[2] = -in[2];
    out[kQuatW] = in[kQuatW];
}

/** Scales a quaternion to unit length, leaving a zero quaternion as it is. */
void util_quaternionNormalise(float *q) {
    float length = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[kQuatW] * q[kQuatW]);
    if (length == 0.0f) {
        return;
    }
    float inv = 1.0f / length;
    q[0] *= inv;
    q[1] *= inv;
    q[2] *= inv;
    q[kQuatW] *= inv;
}
