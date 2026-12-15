// SPDX-License-Identifier: GPL-3.0-or-later
// Portable forms of matched Decomp util functions.
#include "g_util.h"
#include <math.h>
#include <string.h>

// EE CVT.S.W drops low bits. Generated CVT.W.S follows the host rounding mode.
float util_cvtSW(int32_t x) {
    float f = (float)x;
    return fabs((double)f) > fabs((double)x) ? nextafterf(f, 0) : f;
}

int32_t util_cvtWS(float x) {
    x = nearbyintf(x);
    return x >= -0x1p31f && x < 0x1p31f ? (int32_t)x : INT32_MIN;
}

uint32_t util_crcCalc(const uint8_t *data, uint32_t len, const uint32_t *table) {
    uint32_t crc = UINT32_MAX;
    for (uint32_t i = 0; i < len; ++i)
        crc = table[(crc ^ data[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

int util_crcCheck(const uint8_t *data, uint32_t len, const uint32_t *table, uint32_t expected) {
    return util_crcCalc(data, len, table) == expected;
}

unsigned util_PowerOf2(unsigned n) {
    unsigned r = 0;
    for (--n; n; n >>= 1) ++r;
    return r;
}

// The EE shifts keep bit 32 of the rotated seed in memory.
uint32_t util_newrnd2(uint64_t *seed) {
    uint64_t x = ((*seed & 1) << 32) | ((uint32_t)(*seed >> 1));
    x ^= (uint32_t)(*seed << 12);
    *seed = x ^ ((x >> 20) & 0xfff);
    return (uint32_t)*seed;
}

uint32_t util_newrnd(uint64_t *seed, uint32_t *count) {
    ++*count;
    return util_newrnd2(seed);
}

void util_newrndseed(uint64_t *seed, uint32_t *count, uint32_t value) {
    *count = 0;
    *seed = (uint64_t)value + 1;
}

void util_matrixScaleSet(float m[4][4], float x, float y, float z)
{
    memset(m, 0, 16 * sizeof(float));
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
    m[3][3] = 1;
}

void util_matrixTrans(float m[4][4], float x, float y, float z)
{
    util_matrixScaleSet(m, 1, 1, 1);
    util_matrixSetTrans(m, x, y, z);
}

// The matched function ignores the first matrix and interpolation weight.
void util_calInbetweenMatrix(float src[4][4], float dst[4][4])
{
    memmove(dst, src, 16 * sizeof(float));
}

void util_matrixToQuaternion(float q[4], float m[4][4])
{
    float trace = m[0][0] + m[1][1] + m[2][2];
    if (trace > 0) {
        float root = sqrtf(trace + 1);
        float scale = 0.5f / root;
        q[3] = root * 0.5f;
        q[0] = (m[1][2] - m[2][1]) * scale;
        q[1] = (m[2][0] - m[0][2]) * scale;
        q[2] = (m[0][1] - m[1][0]) * scale;
    } else {
        int i = m[1][1] > m[0][0] ? 1 : 0;
        if (m[2][2] > m[i][i]) i = 2;
        int j = (i + 1) % 3, k = (j + 1) % 3;
        float root = sqrtf((m[i][i] - (m[j][j] + m[k][k])) + 1);
        float scale = 0.5f / root;
        float xyz[3];
        xyz[i] = root * 0.5f;
        xyz[j] = (m[i][j] + m[j][i]) * scale;
        xyz[k] = (m[i][k] + m[k][i]) * scale;
        memcpy(q, xyz, sizeof xyz);
        q[3] = (m[j][k] - m[k][j]) * scale;
    }
}

void util_matrixSetTrans(float m[4][4], float x, float y, float z)
{
    m[3][0] = x;
    m[3][1] = y;
    m[3][2] = z;
}

void util_matrixDoScaleX(float m[4][4], float s)
{
    m[0][0] *= s;
    m[1][0] *= s;
    m[2][0] *= s;
    m[3][0] *= s;
}

// EE division by zero saturates to the signed maximum guest bit pattern.
float util_ratio(float numerator, float denominator)
{
    if (denominator != 0.0f) return numerator / denominator;
    uint32_t bits = signbit(numerator) == signbit(denominator) ? 0x7fffffff : 0xffffffff;
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

void util_matrixOrtho(float m[4][4], float l, float b, float r, float t, float n, float f)
{
    m[0][0] = util_ratio(2.0f, r - l);
    m[0][1] = 0.0f;
    m[0][2] = 0.0f;
    m[0][3] = 0.0f;
    m[1][0] = 0.0f;
    m[1][1] = util_ratio(2.0f, t - b);
    m[1][2] = 0.0f;
    m[1][3] = 0.0f;
    m[2][0] = 0.0f;
    m[2][1] = 0.0f;
    m[2][2] = util_ratio(2.0f, n - f);
    m[2][3] = 0.0f;
    m[3][0] = util_ratio(r + l, l - r);
    m[3][1] = util_ratio(t + b, b - t);
    m[3][2] = util_ratio(f + n, n - f);
    m[3][3] = 1.0f;
}

void util_matrixVecMul(float m[4][4], float v[3])
{
    float tmp[3];
    float *m0 = &m[0][0];
    float *m1 = &m[1][0];
    float *m2 = &m[2][0];
    float *m3 = &m[3][0];
    int i;
    for (i = 0; i < 3; i++) {
        tmp[i] = v[0] * m0[i] + v[1] * m1[i] + v[2] * m2[i] + m3[i];
    }
    for (i = 0; i < 3; i++) {
        v[i] = tmp[i];
    }
}

void util_matrixVec3Mul4(float m[4][4], float v[3], float out[4])
{
    int i;
    float *m0 = &m[0][0];
    float *m1 = &m[1][0];
    float *m2 = &m[2][0];
    float *m3 = &m[3][0];
    for (i = 0; i < 4; i++) {
        out[i] = v[0] * m0[i] + v[1] * m1[i] + v[2] * m2[i] + m3[i];
    }
}

void util_matrixVecRot(float m[4][4], float v[3])
{
    float tmp[3];
    float *m0 = &m[0][0];
    float *m1 = &m[1][0];
    float *m2 = &m[2][0];
    int i;
    for (i = 0; i < 3; i++) {
        tmp[i] = v[0] * m0[i] + v[1] * m1[i] + v[2] * m2[i];
    }
    for (i = 0; i < 3; i++) {
        v[i] = tmp[i];
    }
}

void util_matrixVecTrans(float m[4][4], float v[3])
{
    int i;
    for (i = 0; i < 3; i++) {
        v[i] += m[3][i];
    }
}

void util_matrixLerp(float m1[4][4], float m2[4][4], float out[4][4], float t)
{
    float s = 1.0f - t;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            out[i][j] = s * m1[i][j] + t * m2[i][j];
}

void util_quaternionToMatrix(float m[4][4], float *q)
{
    float s, xs, ys, zs, wx, wy, wz, xx, xy, xz, yy, yz, zz;
    float norm = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    // A saturated EE reciprocal times zero stays zero.
    s = norm == 0.0f ? 0.0f : 2.0f / norm;
    xs = q[0] * s;
    ys = q[1] * s;
    zs = q[2] * s;
    wx = q[3] * xs;
    wy = q[3] * ys;
    wz = q[3] * zs;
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
    m[3][3] = 1.0f;
    m[3][0] = m[3][1] = m[3][2] = m[0][3] = m[1][3] = m[2][3] = 0.0f;
}

void util_quaternionLerp(float *q1, float *q2, float *out, float t)
{
    float s = 1.0f - t;
    out[0] = s * q1[0] + t * q2[0];
    out[1] = s * q1[1] + t * q2[1];
    out[2] = s * q1[2] + t * q2[2];
    out[3] = s * q1[3] + t * q2[3];
}

void util_quaternionMul(float *out, float *q1, float *q2)
{
    out[0] = q1[3] * q2[0] + q1[0] * q2[3] + q1[1] * q2[2] - q1[2] * q2[1];
    out[1] = q1[3] * q2[1] + q1[1] * q2[3] + q1[2] * q2[0] - q1[0] * q2[2];
    out[2] = q1[3] * q2[2] + q1[2] * q2[3] + q1[0] * q2[1] - q1[1] * q2[0];
    out[3] = q1[3] * q2[3] - q1[0] * q2[0] - q1[1] * q2[1] - q1[2] * q2[2];
}

void util_quaternionInvert(float *out, float *in)
{
    out[0] = -in[0];
    out[1] = -in[1];
    out[2] = -in[2];
    out[3] = in[3];
}

void util_quaternionNormalise(float *q)
{
    float length = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length == 0.0f) return;
    float inv = 1.0f / length;
    q[0] *= inv;
    q[1] *= inv;
    q[2] *= inv;
    q[3] *= inv;
}
