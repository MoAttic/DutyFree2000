// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_math.h"
#include <stdint.h>

uint32_t util_crcCalc(const uint8_t *data, uint32_t len, const uint32_t *table);
int util_crcCheck(const uint8_t *data, uint32_t len, const uint32_t *table, uint32_t expected);
unsigned util_PowerOf2(unsigned n);
float util_cvtSW(int32_t value);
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
void util_calInbetweenMatrix(float src[MathMatrixSize][MathMatrixSize],
                             float dst[MathMatrixSize][MathMatrixSize]);
void util_matrixVecMul(float m[MathMatrixSize][MathMatrixSize], float v[MathVectorSize]);
void util_quaternionInvert(float *out, float *in);
