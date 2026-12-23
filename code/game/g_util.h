// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_math.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The six bounds of an orthographic view volume. */
typedef struct {
    float left, bottom, right, top, near, far;
} OrthoSpec;

uint32_t util_crcCalc(const uint8_t *data, uint32_t len, const uint32_t *table);
int util_crcCheck(const uint8_t *data, uint32_t len, const uint32_t *table, uint32_t expected);
unsigned util_PowerOf2(unsigned n);
float util_cvtSW(int32_t value);
int32_t util_cvtWS(float value);
float util_ratio(float numerator, float denominator);
// The EE reciprocal of zero is finite. Multiplying a zero vector by it
// keeps signed zeros, unlike multiplying by host infinity.
/** Gives the reciprocal of a length, zero for a zero length. */
static inline float util_normalScale(float length) {
    return length == 0.0f ? 0.0f : 1.0f / length;
}
uint32_t util_newrnd2(uint64_t *seed);
uint32_t util_newrnd(uint64_t *seed, uint32_t *count);
void util_newrndseed(uint64_t *seed, uint32_t *count, uint32_t value);
void util_matrixSetTrans(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z);
void util_matrixScaleSet(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z);
void util_matrixTrans(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z);
void util_matrixToQuaternion(float q[MathQuatSize], float m[MathMatrixSize][MathMatrixSize]);
void util_calInbetweenMatrix(float src[MathMatrixSize][MathMatrixSize],
                             float dst[MathMatrixSize][MathMatrixSize]);
void util_matrixDoScaleX(float m[MathMatrixSize][MathMatrixSize], float s);
void util_matrixOrtho(float m[MathMatrixSize][MathMatrixSize], const OrthoSpec *spec);
void util_matrixVecMul(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]);
void util_matrixVec3Mul4(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize],
                         float out[MathQuatSize]);
void util_matrixVecRot(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]);
void util_matrixVecTrans(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]);
void util_matrixLerp(float m1[MathMatrixSize][MathMatrixSize],
                     float m2[MathMatrixSize][MathMatrixSize],
                     float out[MathMatrixSize][MathMatrixSize], float t);
void util_quaternionToMatrix(float m[MathMatrixSize][MathMatrixSize], float *q);
void util_quaternionLerp(float *q1, float *q2, float *out, float t);
void util_quaternionMul(float *out, float *q1, float *q2);
void util_quaternionInvert(float *out, float *in);
void util_quaternionNormalise(float *q);

#ifdef __cplusplus
}
#endif
