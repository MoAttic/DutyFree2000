// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t util_crcCalc(const uint8_t *data, uint32_t len, const uint32_t *table);
int util_crcCheck(const uint8_t *data, uint32_t len, const uint32_t *table, uint32_t expected);
unsigned util_PowerOf2(unsigned n);
float util_cvtSW(int32_t value);
int32_t util_cvtWS(float value);
float util_ratio(float numerator, float denominator);
// The EE reciprocal of zero is finite. Multiplying a zero vector by it
// keeps signed zeros, unlike multiplying by host infinity.
static inline float util_normalScale(float length) {
    return length == 0.0f ? 0.0f : 1.0f / length;
}
uint32_t util_newrnd2(uint64_t *seed);
uint32_t util_newrnd(uint64_t *seed, uint32_t *count);
void util_newrndseed(uint64_t *seed, uint32_t *count, uint32_t value);
void util_matrixSetTrans(float m[4][4], float x, float y, float z);
void util_matrixScaleSet(float m[4][4], float x, float y, float z);
void util_matrixTrans(float m[4][4], float x, float y, float z);
void util_matrixToQuaternion(float q[4], float m[4][4]);
void util_calInbetweenMatrix(float src[4][4], float dst[4][4]);
void util_matrixDoScaleX(float m[4][4], float s);
void util_matrixOrtho(float m[4][4], float l, float b, float r, float t, float n, float f);
void util_matrixVecMul(float m[4][4], float v[3]);
void util_matrixVec3Mul4(float m[4][4], float v[3], float out[4]);
void util_matrixVecRot(float m[4][4], float v[3]);
void util_matrixVecTrans(float m[4][4], float v[3]);
void util_matrixLerp(float m1[4][4], float m2[4][4], float out[4][4], float t);
void util_quaternionToMatrix(float m[4][4], float *q);
void util_quaternionLerp(float *q1, float *q2, float *out, float t);
void util_quaternionMul(float *out, float *q1, float *q2);
void util_quaternionInvert(float *out, float *in);
void util_quaternionNormalise(float *q);

#ifdef __cplusplus
}
#endif
