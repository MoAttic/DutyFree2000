// SPDX-License-Identifier: GPL-3.0-or-later
// Native SIMD overrides for PS2 SDK libvu0 and newlib memory/string routines.
#include "vu/vu0_lib.h"
#include "g_public.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__) || defined(__arm__)
#define DFS_ARM_TARGET
#endif
#if defined(DFS_ARM_TARGET) || defined(__i386__) || defined(_M_IX86)
#ifndef SIMDE_ENABLE_NATIVE_ALIASES
#define SIMDE_ENABLE_NATIVE_ALIASES
#endif
#include <simde/x86/sse4.1.h>
#else
#include <smmintrin.h>
#endif

namespace vu0_lib {
namespace {

constexpr uint32_t kVectorBytes = 16;
constexpr uint32_t kMatrixBytes = 64;
constexpr uint32_t kXyzBytes = 12;
constexpr int kArgBase = 4;
constexpr int kReturnReg = 2;
constexpr int kFloatArg0 = 12;
constexpr int kFloatArg1 = 13;
constexpr int kBlendKeepW = 0x8;
constexpr uint32_t kScratchpadSegment = 7u;
constexpr uint32_t kScratchpadBase = 0x70000000u;
constexpr uint32_t kPhysicalMask = 0x1fffffffu;
constexpr uint64_t kDoubleExpMask = 0x7ff0000000000000ull;
constexpr uint64_t kDoubleSignMask = 0x8000000000000000ull;
constexpr uint32_t kSegmentShift = 28u;
constexpr uint32_t kQuadAlignMask = 15u;
constexpr int kRow1 = 4;
constexpr int kRow2 = 8;
constexpr int kRow3 = 12;
constexpr int kRowFloats = 4;
constexpr int kLastElement = 15;
constexpr int kLastLane = 3;
constexpr uint32_t kByteMask = 0xffu;
constexpr float kFixedScale4 = 16.0f;
constexpr int kShufX = _MM_SHUFFLE(0, 0, 0, 0);
constexpr int kShufY = _MM_SHUFFLE(1, 1, 1, 1);
constexpr int kShufZ = _MM_SHUFFLE(2, 2, 2, 2);
constexpr int kShufW = _MM_SHUFFLE(3, 3, 3, 3);
constexpr int kShufYzx = _MM_SHUFFLE(3, 0, 2, 1);
constexpr int kShufZxy = _MM_SHUFFLE(3, 1, 0, 2);
constexpr double kInt32Over = 2147483648.0;
constexpr int32_t kInt32Top = 2147483647;
constexpr double kUint32Over = 4294967296.0;
constexpr double kInt64Over = 9223372036854775808.0;
constexpr double kUint64Over = 18446744073709551616.0;

/** Read the i th integer argument register of the call as 32 bits. */
inline uint32_t arg_u32(const R5900Context *ctx, int i) {
    uint32_t v;
    std::memcpy(&v, &ctx->r[kArgBase + i], sizeof v);
    return v;
}

/** Read the i th integer argument register of the call as 64 bits. */
inline uint64_t arg_u64(const R5900Context *ctx, int i) {
    uint64_t v;
    std::memcpy(&v, &ctx->r[kArgBase + i], sizeof v);
    return v;
}

/** Read the i th double argument, flushing a denormal to a signed zero like the EE libgcc. */
inline double arg_f64(const R5900Context *ctx, int i) {
    uint64_t bits = arg_u64(ctx, i);
    if ((bits & kDoubleExpMask) == 0) {
        bits &= kDoubleSignMask;
    }
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

/** Return a 32 bit value, sign extended into the result register. */
inline void ret_u32(R5900Context *ctx, uint32_t v) {
    int64_t ext = static_cast<int32_t>(v);
    std::memcpy(&ctx->r[kReturnReg], &ext, sizeof ext);
}

/** Return a 64 bit value in the result register. */
inline void ret_u64(R5900Context *ctx, uint64_t v) {
    std::memcpy(&ctx->r[kReturnReg], &v, sizeof v);
}

/** Return a double in the result register pair. */
inline void ret_f64(R5900Context *ctx, double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof bits);
    ret_u64(ctx, bits);
}

/** A guest address range to map, and where to report the bytes that remain after its start. */
struct GuestWindow {
    uint32_t addr;
    uint32_t len;
    uint32_t *avail;
};

/** Map a guest address range to host memory, or raise an address error and abort. */
inline uint8_t *map_window(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt, const GuestWindow &w) {
    if ((w.addr >> kSegmentShift) == kScratchpadSegment) {
        const uint32_t off = w.addr - kScratchpadBase;
        if (off > PS2Runtime::scratchpadSize || w.len > PS2Runtime::scratchpadSize - off) {
            rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            std::abort();
        }
        if (w.avail) {
            *w.avail = PS2Runtime::scratchpadSize - off;
        }
        return PS2Runtime::scratchpad() + off;
    }
    const uint32_t off = w.addr & kPhysicalMask;
    if (!ram || off > PS2_RAM_SIZE || w.len > PS2_RAM_SIZE - off) {
        rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    if (w.avail) {
        *w.avail = PS2_RAM_SIZE - off;
    }
    return ram + off;
}

/** Map len bytes of guest memory at addr to host memory. */
inline uint8_t *byte_ptr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt, uint32_t addr,
                         uint32_t len) {
    return map_window(ram, ctx, rt, GuestWindow{addr, len, nullptr});
}

/** Map one byte of guest memory at addr and report how many bytes remain from there. */
inline uint8_t *byte_room(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt, uint32_t addr,
                          uint32_t &avail) {
    return map_window(ram, ctx, rt, GuestWindow{addr, 1, &avail});
}

/** Map a guest quad word address range to host floats. */
inline float *qword_ptr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt, uint32_t addr,
                        uint32_t bytes) {
    return reinterpret_cast<float *>(byte_ptr(ram, ctx, rt, addr & ~kQuadAlignMask, bytes));
}

/** Transform the vector v by the matrix rows m0 to m3. */
inline __m128 transform_vec(__m128 m0, __m128 m1, __m128 m2, __m128 m3, __m128 v) {
    __m128 acc = _mm_mul_ps(m0, _mm_shuffle_ps(v, v, kShufX));
    acc = _mm_add_ps(acc, _mm_mul_ps(m1, _mm_shuffle_ps(v, v, kShufY)));
    acc = _mm_add_ps(acc, _mm_mul_ps(m2, _mm_shuffle_ps(v, v, kShufZ)));
    return _mm_add_ps(acc, _mm_mul_ps(m3, _mm_shuffle_ps(v, v, kShufW)));
}

/** Store four integer lanes to a possibly unaligned float address. */
inline void store_i32x4(float *dst, __m128i v) {
    _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), v);
}

/** Load four integer lanes from a possibly unaligned float address. */
inline __m128i load_i32x4(const float *src) {
    return _mm_loadu_si128(reinterpret_cast<const __m128i *>(src));
}

/** Convert four floats to integers after scaling them, truncating toward zero. */
inline __m128i ftoi_scaled(__m128 v, float scale) {
    const __m128 scaled = scale == 1.0f ? v : _mm_mul_ps(v, _mm_set1_ps(scale));
    return _mm_cvttps_epi32(scaled);
}

} // namespace

/** Apply a matrix to a vector: out = m * in. */
void sceVu0ApplyMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *m = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kMatrixBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    const __m128 m0 = _mm_loadu_ps(m + 0);
    const __m128 m1 = _mm_loadu_ps(m + kRow1);
    const __m128 m2 = _mm_loadu_ps(m + kRow2);
    const __m128 m3 = _mm_loadu_ps(m + kRow3);
    const __m128 v = _mm_loadu_ps(in);
    _mm_storeu_ps(out, transform_vec(m0, m1, m2, m3, v));
}

/** Multiply two matrices row by row, and tell the game view hook about the product. */
void sceVu0MulMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kMatrixBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kMatrixBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kMatrixBytes);
    const __m128 m0 = _mm_loadu_ps(a + 0);
    const __m128 m1 = _mm_loadu_ps(a + kRow1);
    const __m128 m2 = _mm_loadu_ps(a + kRow2);
    const __m128 m3 = _mm_loadu_ps(a + kRow3);
    for (int i = 0; i < kRowFloats; ++i) {
        const ptrdiff_t at = static_cast<ptrdiff_t>(i) * kRowFloats;
        const __m128 row = _mm_loadu_ps(b + at);
        _mm_storeu_ps(out + at, transform_vec(m0, m1, m2, m3, row));
    }
    game_view_after_multiply(ram, arg_u32(ctx, 0));
}

/** Compute the cross product of the xyz parts of two vectors, with w cleared. */
void sceVu0OuterProduct(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    const __m128 va = _mm_loadu_ps(a);
    const __m128 vb = _mm_loadu_ps(b);
    const __m128 a_yzx = _mm_shuffle_ps(va, va, kShufYzx);
    const __m128 b_zxy = _mm_shuffle_ps(vb, vb, kShufZxy);
    const __m128 a_zxy = _mm_shuffle_ps(va, va, kShufZxy);
    const __m128 b_yzx = _mm_shuffle_ps(vb, vb, kShufYzx);
    const __m128 res = _mm_sub_ps(_mm_mul_ps(a_yzx, b_zxy), _mm_mul_ps(a_zxy, b_yzx));
    const __m128 zero_w = _mm_blend_ps(res, _mm_setzero_ps(), kBlendKeepW);
    _mm_storeu_ps(out, zero_w);
}

/** Compute the dot product of the xyz parts of two vectors into the float result register. */
void sceVu0InnerProduct(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    ctx->f[0] = (a[0] * b[0] + a[1] * b[1]) + a[2] * b[2];
}

/** Scale the xyz part of a vector to unit length, with w cleared. */
void sceVu0Normalize(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float x = in[0], y = in[1], z = in[2];
    const float len = std::sqrt((x * x + y * y) + z * z);
    const float q = 1.0f / len;
    out[0] = x * q;
    out[1] = y * q;
    out[2] = z * q;
    out[kLastLane] = 0.0f;
}

/** Transpose a 4x4 matrix. */
void sceVu0TransposeMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kMatrixBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kMatrixBytes);
    __m128 r0 = _mm_loadu_ps(in + 0);
    __m128 r1 = _mm_loadu_ps(in + kRow1);
    __m128 r2 = _mm_loadu_ps(in + kRow2);
    __m128 r3 = _mm_loadu_ps(in + kRow3);
    _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
    _mm_storeu_ps(out + 0, r0);
    _mm_storeu_ps(out + kRow1, r1);
    _mm_storeu_ps(out + kRow2, r2);
    _mm_storeu_ps(out + kRow3, r3);
}

/** Invert a rigid transform matrix: transpose the rotation and negate the rotated translation. */
void sceVu0InversMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kMatrixBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kMatrixBytes);
    __m128 r0 = _mm_loadu_ps(in + 0);
    __m128 r1 = _mm_loadu_ps(in + kRow1);
    __m128 r2 = _mm_loadu_ps(in + kRow2);
    const __m128 t = _mm_loadu_ps(in + kRow3);
    __m128 r3 = _mm_set_ps(in[kLastElement], 0.0f, 0.0f, 0.0f);
    _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
    __m128 acc = _mm_mul_ps(r0, _mm_shuffle_ps(t, t, kShufX));
    acc = _mm_add_ps(acc, _mm_mul_ps(r1, _mm_shuffle_ps(t, t, kShufY)));
    acc = _mm_add_ps(acc, _mm_mul_ps(r2, _mm_shuffle_ps(t, t, kShufZ)));
    const __m128 neg = _mm_sub_ps(_mm_setzero_ps(), acc);
    const __m128 out3 = _mm_blend_ps(neg, t, kBlendKeepW);
    _mm_storeu_ps(out + 0, r0);
    _mm_storeu_ps(out + kRow1, r1);
    _mm_storeu_ps(out + kRow2, r2);
    _mm_storeu_ps(out + kRow3, out3);
}

/** Divide every lane of a vector by the float argument. */
void sceVu0DivVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float q = 1.0f / ctx->f[kFloatArg0];
    _mm_storeu_ps(out, _mm_mul_ps(_mm_loadu_ps(in), _mm_set1_ps(q)));
}

/** Divide the xyz lanes of a vector by the float argument and keep w. */
void sceVu0DivVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const __m128 v = _mm_loadu_ps(in);
    const float q = 1.0f / ctx->f[kFloatArg0];
    _mm_storeu_ps(out, _mm_blend_ps(_mm_mul_ps(v, _mm_set1_ps(q)), v, kBlendKeepW));
}

/** Blend two vectors by the float argument w: a * w + b * (1 - w). */
void sceVu0InterVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    const float w = ctx->f[kFloatArg0];
    const __m128 res = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(a), _mm_set1_ps(w)),
                                  _mm_mul_ps(_mm_loadu_ps(b), _mm_set1_ps(1.0f - w)));
    _mm_storeu_ps(out, res);
}

/** Blend the xyz lanes of two vectors by the float argument and keep the w of the first. */
void sceVu0InterVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    const float w = ctx->f[kFloatArg0];
    const __m128 va = _mm_loadu_ps(a);
    const __m128 res = _mm_add_ps(_mm_mul_ps(va, _mm_set1_ps(w)),
                                  _mm_mul_ps(_mm_loadu_ps(b), _mm_set1_ps(1.0f - w)));
    _mm_storeu_ps(out, _mm_blend_ps(res, va, kBlendKeepW));
}

/** Add two vectors lane by lane. */
void sceVu0AddVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    _mm_storeu_ps(out, _mm_add_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
}

/** Subtract the second vector from the first lane by lane. */
void sceVu0SubVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    _mm_storeu_ps(out, _mm_sub_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
}

/** Multiply two vectors lane by lane. */
void sceVu0MulVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    _mm_storeu_ps(out, _mm_mul_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
}

/** Multiply every lane of a vector by the float argument. */
void sceVu0ScaleVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    _mm_storeu_ps(out, _mm_mul_ps(_mm_loadu_ps(in), _mm_set1_ps(ctx->f[kFloatArg0])));
}

/** Multiply the xyz lanes of a vector by the float argument and keep w. */
void sceVu0ScaleVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    const __m128 v = _mm_loadu_ps(in);
    _mm_storeu_ps(out,
                  _mm_blend_ps(_mm_mul_ps(v, _mm_set1_ps(ctx->f[kFloatArg0])), v, kBlendKeepW));
}

/** Copy a matrix and add a translation vector to its last row, keeping the w of that row. */
void sceVu0TransMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kMatrixBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kMatrixBytes);
    const float *off = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), kVectorBytes);
    const __m128 r0 = _mm_loadu_ps(in + 0);
    const __m128 r1 = _mm_loadu_ps(in + kRow1);
    const __m128 r2 = _mm_loadu_ps(in + kRow2);
    const __m128 r3 = _mm_loadu_ps(in + kRow3);
    const __m128 vo = _mm_loadu_ps(off);
    _mm_storeu_ps(out + 0, r0);
    _mm_storeu_ps(out + kRow1, r1);
    _mm_storeu_ps(out + kRow2, r2);
    _mm_storeu_ps(out + kRow3, _mm_blend_ps(_mm_add_ps(r3, vo), r3, kBlendKeepW));
}

/** Copy a vector. */
void sceVu0CopyVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    std::memmove(out, in, kVectorBytes);
}

/** Copy the xyz lanes of a vector. */
void sceVu0CopyVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    uint8_t *out = byte_ptr(ram, ctx, rt, arg_u32(ctx, 0), kXyzBytes);
    const uint8_t *in = byte_ptr(ram, ctx, rt, arg_u32(ctx, 1), kXyzBytes);
    std::memmove(out, in, kXyzBytes);
}

/** Copy a matrix. */
void sceVu0CopyMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kMatrixBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kMatrixBytes);
    std::memmove(out, in, kMatrixBytes);
}

/** Write the identity matrix. */
void sceVu0UnitMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kMatrixBytes);
    alignas(16) static constexpr float kIdentity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::memcpy(out, kIdentity, kMatrixBytes);
}

/** Convert a vector of floats to fixed point with four fraction bits. */
void sceVu0FTOI4Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    store_i32x4(out, ftoi_scaled(_mm_loadu_ps(in), kFixedScale4));
}

/** Convert a vector of floats to integers. */
void sceVu0FTOI0Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    store_i32x4(out, ftoi_scaled(_mm_loadu_ps(in), 1.0f));
}

/** Convert a vector of fixed point numbers with four fraction bits to floats. */
void sceVu0ITOF4Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    _mm_storeu_ps(out,
                  _mm_mul_ps(_mm_cvtepi32_ps(load_i32x4(in)), _mm_set1_ps(1.0f / kFixedScale4)));
}

/** Convert a vector of integers to floats. */
void sceVu0ITOF0Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), kVectorBytes);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), kVectorBytes);
    _mm_storeu_ps(out, _mm_cvtepi32_ps(load_i32x4(in)));
}

/** Copy n bytes between guest buffers and return the destination, as memcpy does. */
void libc_memcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    const uint32_t src_addr = arg_u32(ctx, 1);
    const uint32_t n = arg_u32(ctx, 2);
    if (n) {
        uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, n);
        const uint8_t *src = byte_ptr(ram, ctx, rt, src_addr, n);
        std::memmove(dst, src, n);
    }
    ret_u32(ctx, dst_addr);
}

/** Copy n bytes between guest buffers that may overlap, as memmove does. */
void libc_memmove(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    const uint32_t src_addr = arg_u32(ctx, 1);
    const uint32_t n = arg_u32(ctx, 2);
    if (n) {
        uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, n);
        const uint8_t *src = byte_ptr(ram, ctx, rt, src_addr, n);
        std::memmove(dst, src, n);
    }
    ret_u32(ctx, dst_addr);
}

/** Fill n bytes of a guest buffer with a byte value and return the buffer, as memset does. */
void libc_memset(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    const int val = static_cast<int>(arg_u32(ctx, 1) & kByteMask);
    const uint32_t n = arg_u32(ctx, 2);
    if (n) {
        uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, n);
        std::memset(dst, val, n);
    }
    ret_u32(ctx, dst_addr);
}

/** Compare two guest strings, and raise an address error when one runs off its memory. */
void libc_strcmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    uint32_t av = 0, bv = 0;
    const auto *a = byte_room(ram, ctx, rt, arg_u32(ctx, 0), av);
    const auto *b = byte_room(ram, ctx, rt, arg_u32(ctx, 1), bv);
    const uint32_t limit = av < bv ? av : bv;
    for (uint32_t i = 0; i < limit; ++i) {
        if (a[i] != b[i] || a[i] == 0) {
            ret_u32(ctx,
                    static_cast<uint32_t>(static_cast<int32_t>(a[i]) - static_cast<int32_t>(b[i])));
            return;
        }
    }
    rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
    std::abort();
}

/** Compare at most n bytes of two guest strings, and raise an address error when one runs off. */
void libc_strncmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t n = arg_u32(ctx, 2);
    if (!n) {
        ret_u32(ctx, 0);
        return;
    }
    uint32_t av = 0, bv = 0;
    const auto *a = byte_room(ram, ctx, rt, arg_u32(ctx, 0), av);
    const auto *b = byte_room(ram, ctx, rt, arg_u32(ctx, 1), bv);
    const uint32_t limit = av < bv ? av : bv;
    const uint32_t bound = n < limit ? n : limit;
    for (uint32_t i = 0; i < bound; ++i) {
        if (a[i] != b[i] || a[i] == 0) {
            ret_u32(ctx,
                    static_cast<uint32_t>(static_cast<int32_t>(a[i]) - static_cast<int32_t>(b[i])));
            return;
        }
    }
    if (bound == n) {
        ret_u32(ctx, 0);
        return;
    }
    rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
    std::abort();
}

/** Copy a guest string with its terminator and return the destination. */
void libc_strcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    uint32_t dv = 0, sv = 0;
    uint8_t *dst = byte_room(ram, ctx, rt, dst_addr, dv);
    const uint8_t *src = byte_room(ram, ctx, rt, arg_u32(ctx, 1), sv);
    const uint32_t limit = dv < sv ? dv : sv;
    for (uint32_t i = 0; i < limit; ++i) {
        dst[i] = src[i];
        if (src[i] == 0) {
            ret_u32(ctx, dst_addr);
            return;
        }
    }
    rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
    std::abort();
}

/** Copy at most n bytes of a guest string and pad with zeros, as strncpy does. */
void libc_strncpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    const uint32_t n = arg_u32(ctx, 2);
    if (n) {
        uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, n);
        uint32_t sv = 0;
        const uint8_t *src = byte_room(ram, ctx, rt, arg_u32(ctx, 1), sv);
        uint32_t i = 0;
        const uint32_t bound = n < sv ? n : sv;
        for (; i < bound && src[i] != 0; ++i) {
            dst[i] = src[i];
        }
        if (i < n && i == sv) {
            rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            std::abort();
        }
        if (i < n) {
            std::memset(dst + i, 0, n - i);
        }
    }
    ret_u32(ctx, dst_addr);
}

/** Return the length of a guest string, and raise an address error when it has no terminator. */
void libc_strlen(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    uint32_t sv = 0;
    const uint8_t *s = byte_room(ram, ctx, rt, arg_u32(ctx, 0), sv);
    const auto *end = static_cast<const uint8_t *>(std::memchr(s, 0, sv));
    if (!end) {
        rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    ret_u32(ctx, static_cast<uint32_t>(end - s));
}

/** Find a byte in a guest string and return its address, or zero when the string ends first. */
void libc_strchr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t s_addr = arg_u32(ctx, 0);
    const uint8_t target = static_cast<uint8_t>(arg_u32(ctx, 1) & kByteMask);
    uint32_t sv = 0;
    const uint8_t *s = byte_room(ram, ctx, rt, s_addr, sv);
    for (uint32_t i = 0; i < sv; ++i) {
        if (s[i] == target) {
            ret_u32(ctx, s_addr + i);
            return;
        }
        if (s[i] == 0) {
            ret_u32(ctx, 0);
            return;
        }
    }
    rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
    std::abort();
}

/** Return the sine of the float argument. */
void libm_sinf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::sin(ctx->f[kFloatArg0]);
}

/** Return the cosine of the float argument. */
void libm_cosf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::cos(ctx->f[kFloatArg0]);
}

/** Return the tangent of the float argument. */
void libm_tanf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::tan(ctx->f[kFloatArg0]);
}

/** Return the square root of the float argument. */
void libm_sqrtf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::sqrt(ctx->f[kFloatArg0]);
}

/** Return the arc cosine of the float argument. */
void libm_acosf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::acos(ctx->f[kFloatArg0]);
}

/** Return the arc sine of the float argument. */
void libm_asinf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::asin(ctx->f[kFloatArg0]);
}

/** Return the arc tangent of the quotient of the two float arguments. */
void libm_atan2f(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::atan2(ctx->f[kFloatArg0], ctx->f[kFloatArg1]);
}

/** Return the arc tangent of the float argument. */
void libm_atanf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::atan(ctx->f[kFloatArg0]);
}

/** Return the float argument rounded down. */
void libm_floorf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::floor(ctx->f[kFloatArg0]);
}

/** Return the magnitude of the float argument. */
void libm_fabsf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::fabs(ctx->f[kFloatArg0]);
}

/** Return the first float argument raised to the second. */
void libm_powf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::pow(ctx->f[kFloatArg0], ctx->f[kFloatArg1]);
}

/** Add two doubles, as the libgcc soft double add does. */
void libgcc_dpadd(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) + arg_f64(ctx, 1));
}

/** Subtract two doubles, as the libgcc soft double subtract does. */
void libgcc_dpsub(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) - arg_f64(ctx, 1));
}

/** Multiply two doubles, as the libgcc soft double multiply does. */
void libgcc_dpmul(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) * arg_f64(ctx, 1));
}

/** Divide two doubles, as the libgcc soft double divide does. */
void libgcc_dpdiv(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) / arg_f64(ctx, 1));
}

/** Compare two doubles into minus one, zero or one, with one for unordered. */
void libgcc_dpcmp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0), b = arg_f64(ctx, 1);
    int32_t res = 1;
    if (std::isnan(a) || std::isnan(b)) {
        res = 1;
    } else if (a < b) {
        res = -1;
    } else if (a == b) {
        res = 0;
    }
    ret_u32(ctx, static_cast<uint32_t>(res));
}

/** Convert a 32 bit integer to a double. */
void libgcc_litodp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, static_cast<double>(static_cast<int32_t>(arg_u32(ctx, 0))));
}

/** Convert a double to a saturated 32 bit integer, with NaN as zero. */
void libgcc_dptoli(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    int32_t res;
    if (std::isnan(a)) {
        res = 0;
    } else if (a >= kInt32Over) {
        res = kInt32Top;
    } else if (a <= -kInt32Over) {
        res = -kInt32Top - 1;
    } else {
        res = static_cast<int32_t>(a);
    }
    ret_u32(ctx, static_cast<uint32_t>(res));
}

/** Convert a double to a saturated unsigned 32 bit integer, with NaN and negatives as zero. */
void libgcc_dptoul(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    uint32_t res;
    if (std::isnan(a) || a < 0.0) {
        res = 0;
    } else if (a >= kUint32Over) {
        res = ~0u;
    } else {
        res = static_cast<uint32_t>(a);
    }
    ret_u32(ctx, res);
}

/** Narrow a double to a float. */
void libgcc_dptofp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = static_cast<float>(arg_f64(ctx, 0));
}

/** Widen a float to a double. */
void libgcc_fptodp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, static_cast<double>(ctx->f[kFloatArg0]));
}

/** Negate a double by flipping its sign bit. */
void libgcc_negdf2(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_u64(ctx, arg_u64(ctx, 0) ^ kDoubleSignMask);
}

/** Convert a 64 bit integer to a double. */
void libgcc_floatdidf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, static_cast<double>(static_cast<int64_t>(arg_u64(ctx, 0))));
}

/** Convert a double to a saturated 64 bit integer, with NaN as zero. */
void libgcc_fixdfdi(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    int64_t res;
    if (std::isnan(a)) {
        res = 0;
    } else if (a >= kInt64Over) {
        res = INT64_MAX;
    } else if (a <= -kInt64Over) {
        res = INT64_MIN;
    } else {
        res = static_cast<int64_t>(a);
    }
    ret_u64(ctx, static_cast<uint64_t>(res));
}

/** Convert a double to a saturated unsigned 64 bit integer, with NaN and negatives as zero. */
void libgcc_fixunsdfdi(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    uint64_t res;
    if (std::isnan(a) || a < 0.0) {
        res = 0;
    } else if (a >= kUint64Over) {
        res = UINT64_MAX;
    } else {
        res = static_cast<uint64_t>(a);
    }
    ret_u64(ctx, res);
}

} // namespace vu0_lib
