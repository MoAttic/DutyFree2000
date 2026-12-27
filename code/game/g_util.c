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

// The matched function ignores the first matrix and interpolation weight.
/** Copies the source matrix to the destination. */
void util_calInbetweenMatrix(float src[MathMatrixSize][MathMatrixSize],
                             float dst[MathMatrixSize][MathMatrixSize]) {
    bytes_move(dst, src, kMatrixBytes);
}

/** Sets the translation row of a matrix. */
void util_matrixSetTrans(float m[MathMatrixSize][MathMatrixSize], float x, float y, float z) {
    m[kMatrixW][0] = x;
    m[kMatrixW][1] = y;
    m[kMatrixW][2] = z;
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

/** Gives the conjugate of a quaternion. */
void util_quaternionInvert(float *out, float *in) {
    out[0] = -in[0];
    out[1] = -in[1];
    out[2] = -in[2];
    out[kQuatW] = in[kQuatW];
}
