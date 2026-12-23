// SPDX-License-Identifier: GPL-3.0-or-later
// Native SIMD overrides for PS2 SDK libvu0 and newlib memory/string routines.
#include "vu/vu0_lib.h"
#include "g_public.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__) || defined(__arm__) || defined(__i386__) || defined(_M_IX86)
#ifndef SIMDE_ENABLE_NATIVE_ALIASES
#define SIMDE_ENABLE_NATIVE_ALIASES
#endif
#include <simde/x86/sse4.1.h>
#else
#include <smmintrin.h>
#endif

namespace vu0_lib {
namespace {

inline uint32_t arg_u32(const R5900Context *ctx, int i) {
    uint32_t v;
    std::memcpy(&v, &ctx->r[4 + i], sizeof v);
    return v;
}

inline uint64_t arg_u64(const R5900Context *ctx, int i) {
    uint64_t v;
    std::memcpy(&v, &ctx->r[4 + i], sizeof v);
    return v;
}

inline double arg_f64(const R5900Context *ctx, int i) {
    uint64_t bits = arg_u64(ctx, i);
    // Match EE libgcc __unpack_d: flush denormal doubles to signed zero.
    if ((bits & 0x7ff0000000000000ull) == 0)
        bits &= 0x8000000000000000ull;
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

inline void ret_u32(R5900Context *ctx, uint32_t v) {
    int64_t ext = static_cast<int32_t>(v);
    std::memcpy(&ctx->r[2], &ext, sizeof ext);
}

inline void ret_u64(R5900Context *ctx, uint64_t v) {
    std::memcpy(&ctx->r[2], &v, sizeof v);
}

inline void ret_f64(R5900Context *ctx, double d) {
    uint64_t bits;
    std::memcpy(&bits, &d, sizeof bits);
    ret_u64(ctx, bits);
}

inline uint8_t *byte_ptr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt, uint32_t addr,
                         uint32_t len, uint32_t *avail = nullptr) {
    if ((addr >> 28) == 7u) {
        const uint32_t off = addr - 0x70000000u;
        if (off > PS2Runtime::scratchpadSize || len > PS2Runtime::scratchpadSize - off) {
            rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            std::abort();
        }
        if (avail)
            *avail = PS2Runtime::scratchpadSize - off;
        return PS2Runtime::scratchpad() + off;
    }
    const uint32_t off = addr & 0x1fffffffu;
    if (!ram || off > PS2_RAM_SIZE || len > PS2_RAM_SIZE - off) {
        rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    if (avail)
        *avail = PS2_RAM_SIZE - off;
    return ram + off;
}

inline float *qword_ptr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt, uint32_t addr,
                        uint32_t bytes) {
    return reinterpret_cast<float *>(byte_ptr(ram, ctx, rt, addr & ~15u, bytes));
}

inline __m128 transform_vec(__m128 m0, __m128 m1, __m128 m2, __m128 m3, __m128 v) {
    __m128 acc = _mm_mul_ps(m0, _mm_shuffle_ps(v, v, _MM_SHUFFLE(0, 0, 0, 0)));
    acc = _mm_add_ps(acc, _mm_mul_ps(m1, _mm_shuffle_ps(v, v, _MM_SHUFFLE(1, 1, 1, 1))));
    acc = _mm_add_ps(acc, _mm_mul_ps(m2, _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 2, 2, 2))));
    return _mm_add_ps(acc, _mm_mul_ps(m3, _mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 3, 3, 3))));
}

inline void store_i32x4(float *dst, __m128i v) {
    _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), v);
}

inline __m128i load_i32x4(const float *src) {
    return _mm_loadu_si128(reinterpret_cast<const __m128i *>(src));
}

inline __m128i ftoi_scaled(__m128 v, float scale) {
    const __m128 scaled = scale == 1.0f ? v : _mm_mul_ps(v, _mm_set1_ps(scale));
    return _mm_cvttps_epi32(scaled);
}

} // namespace

void sceVu0ApplyMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *m = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 64);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    const __m128 m0 = _mm_loadu_ps(m + 0);
    const __m128 m1 = _mm_loadu_ps(m + 4);
    const __m128 m2 = _mm_loadu_ps(m + 8);
    const __m128 m3 = _mm_loadu_ps(m + 12);
    const __m128 v = _mm_loadu_ps(in);
    _mm_storeu_ps(out, transform_vec(m0, m1, m2, m3, v));
}

void sceVu0MulMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 64);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 64);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 64);
    const __m128 m0 = _mm_loadu_ps(a + 0);
    const __m128 m1 = _mm_loadu_ps(a + 4);
    const __m128 m2 = _mm_loadu_ps(a + 8);
    const __m128 m3 = _mm_loadu_ps(a + 12);
    for (int i = 0; i < 4; ++i) {
        const __m128 row = _mm_loadu_ps(b + i * 4);
        _mm_storeu_ps(out + i * 4, transform_vec(m0, m1, m2, m3, row));
    }
    game_view_after_multiply(ram, arg_u32(ctx, 0));
}

void sceVu0OuterProduct(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    const __m128 va = _mm_loadu_ps(a);
    const __m128 vb = _mm_loadu_ps(b);
    const __m128 a_yzx = _mm_shuffle_ps(va, va, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 b_zxy = _mm_shuffle_ps(vb, vb, _MM_SHUFFLE(3, 1, 0, 2));
    const __m128 a_zxy = _mm_shuffle_ps(va, va, _MM_SHUFFLE(3, 1, 0, 2));
    const __m128 b_yzx = _mm_shuffle_ps(vb, vb, _MM_SHUFFLE(3, 0, 2, 1));
    const __m128 res = _mm_sub_ps(_mm_mul_ps(a_yzx, b_zxy), _mm_mul_ps(a_zxy, b_yzx));
    const __m128 zero_w = _mm_insert_ps(res, res, 0x08);
    _mm_storeu_ps(out, zero_w);
}

void sceVu0InnerProduct(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    ctx->f[0] = (a[0] * b[0] + a[1] * b[1]) + a[2] * b[2];
}

void sceVu0Normalize(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float x = in[0], y = in[1], z = in[2];
    const float len = std::sqrt((x * x + y * y) + z * z);
    const float q = 1.0f / len;
    out[0] = x * q;
    out[1] = y * q;
    out[2] = z * q;
    out[3] = 0.0f;
}

void sceVu0TransposeMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 64);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 64);
    __m128 r0 = _mm_loadu_ps(in + 0);
    __m128 r1 = _mm_loadu_ps(in + 4);
    __m128 r2 = _mm_loadu_ps(in + 8);
    __m128 r3 = _mm_loadu_ps(in + 12);
    _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
    _mm_storeu_ps(out + 0, r0);
    _mm_storeu_ps(out + 4, r1);
    _mm_storeu_ps(out + 8, r2);
    _mm_storeu_ps(out + 12, r3);
}

void sceVu0InversMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 64);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 64);
    __m128 r0 = _mm_loadu_ps(in + 0);
    __m128 r1 = _mm_loadu_ps(in + 4);
    __m128 r2 = _mm_loadu_ps(in + 8);
    const __m128 t = _mm_loadu_ps(in + 12);
    __m128 r3 = _mm_set_ps(in[15], 0.0f, 0.0f, 0.0f);
    _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
    __m128 acc = _mm_mul_ps(r0, _mm_shuffle_ps(t, t, _MM_SHUFFLE(0, 0, 0, 0)));
    acc = _mm_add_ps(acc, _mm_mul_ps(r1, _mm_shuffle_ps(t, t, _MM_SHUFFLE(1, 1, 1, 1))));
    acc = _mm_add_ps(acc, _mm_mul_ps(r2, _mm_shuffle_ps(t, t, _MM_SHUFFLE(2, 2, 2, 2))));
    const __m128 neg = _mm_sub_ps(_mm_setzero_ps(), acc);
    const __m128 out3 = _mm_blend_ps(neg, t, 0x8);
    _mm_storeu_ps(out + 0, r0);
    _mm_storeu_ps(out + 4, r1);
    _mm_storeu_ps(out + 8, r2);
    _mm_storeu_ps(out + 12, out3);
}

void sceVu0DivVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float q = 1.0f / ctx->f[12];
    _mm_storeu_ps(out, _mm_mul_ps(_mm_loadu_ps(in), _mm_set1_ps(q)));
}

void sceVu0DivVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const __m128 v = _mm_loadu_ps(in);
    const float q = 1.0f / ctx->f[12];
    _mm_storeu_ps(out, _mm_blend_ps(_mm_mul_ps(v, _mm_set1_ps(q)), v, 0x8));
}

void sceVu0InterVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    const float w = ctx->f[12];
    const __m128 res = _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(a), _mm_set1_ps(w)),
                                  _mm_mul_ps(_mm_loadu_ps(b), _mm_set1_ps(1.0f - w)));
    _mm_storeu_ps(out, res);
}

void sceVu0InterVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    const float w = ctx->f[12];
    const __m128 va = _mm_loadu_ps(a);
    const __m128 res = _mm_add_ps(_mm_mul_ps(va, _mm_set1_ps(w)),
                                  _mm_mul_ps(_mm_loadu_ps(b), _mm_set1_ps(1.0f - w)));
    _mm_storeu_ps(out, _mm_blend_ps(res, va, 0x8));
}

void sceVu0AddVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    _mm_storeu_ps(out, _mm_add_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
}

void sceVu0SubVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    _mm_storeu_ps(out, _mm_sub_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
}

void sceVu0MulVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *a = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const float *b = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    _mm_storeu_ps(out, _mm_mul_ps(_mm_loadu_ps(a), _mm_loadu_ps(b)));
}

void sceVu0ScaleVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    _mm_storeu_ps(out, _mm_mul_ps(_mm_loadu_ps(in), _mm_set1_ps(ctx->f[12])));
}

void sceVu0ScaleVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    const __m128 v = _mm_loadu_ps(in);
    _mm_storeu_ps(out, _mm_blend_ps(_mm_mul_ps(v, _mm_set1_ps(ctx->f[12])), v, 0x8));
}

void sceVu0TransMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 64);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 64);
    const float *off = qword_ptr(ram, ctx, rt, arg_u32(ctx, 2), 16);
    const __m128 r0 = _mm_loadu_ps(in + 0);
    const __m128 r1 = _mm_loadu_ps(in + 4);
    const __m128 r2 = _mm_loadu_ps(in + 8);
    const __m128 r3 = _mm_loadu_ps(in + 12);
    const __m128 vo = _mm_loadu_ps(off);
    _mm_storeu_ps(out + 0, r0);
    _mm_storeu_ps(out + 4, r1);
    _mm_storeu_ps(out + 8, r2);
    _mm_storeu_ps(out + 12, _mm_blend_ps(_mm_add_ps(r3, vo), r3, 0x8));
}

void sceVu0CopyVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    std::memmove(out, in, 16);
}

void sceVu0CopyVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    uint8_t *out = byte_ptr(ram, ctx, rt, arg_u32(ctx, 0), 12);
    const uint8_t *in = byte_ptr(ram, ctx, rt, arg_u32(ctx, 1), 12);
    std::memmove(out, in, 12);
}

void sceVu0CopyMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 64);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 64);
    std::memmove(out, in, 64);
}

void sceVu0UnitMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 64);
    alignas(16) static constexpr float kIdentity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::memcpy(out, kIdentity, 64);
}

void sceVu0FTOI4Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    store_i32x4(out, ftoi_scaled(_mm_loadu_ps(in), 16.0f));
}

void sceVu0FTOI0Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    store_i32x4(out, ftoi_scaled(_mm_loadu_ps(in), 1.0f));
}

void sceVu0ITOF4Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    _mm_storeu_ps(out, _mm_mul_ps(_mm_cvtepi32_ps(load_i32x4(in)), _mm_set1_ps(1.0f / 16.0f)));
}

void sceVu0ITOF0Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    float *out = qword_ptr(ram, ctx, rt, arg_u32(ctx, 0), 16);
    const float *in = qword_ptr(ram, ctx, rt, arg_u32(ctx, 1), 16);
    _mm_storeu_ps(out, _mm_cvtepi32_ps(load_i32x4(in)));
}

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

void libc_memmove(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    libc_memcpy(ram, ctx, rt);
}

void libc_memset(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    const int val = static_cast<int>(arg_u32(ctx, 1) & 0xffu);
    const uint32_t n = arg_u32(ctx, 2);
    if (n) {
        uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, n);
        std::memset(dst, val, n);
    }
    ret_u32(ctx, dst_addr);
}

void libc_strcmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    uint32_t av = 0, bv = 0;
    const auto *a = byte_ptr(ram, ctx, rt, arg_u32(ctx, 0), 1, &av);
    const auto *b = byte_ptr(ram, ctx, rt, arg_u32(ctx, 1), 1, &bv);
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

void libc_strncmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t n = arg_u32(ctx, 2);
    if (!n) {
        ret_u32(ctx, 0);
        return;
    }
    uint32_t av = 0, bv = 0;
    const auto *a = byte_ptr(ram, ctx, rt, arg_u32(ctx, 0), 1, &av);
    const auto *b = byte_ptr(ram, ctx, rt, arg_u32(ctx, 1), 1, &bv);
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

void libc_strcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    uint32_t dv = 0, sv = 0;
    uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, 1, &dv);
    const uint8_t *src = byte_ptr(ram, ctx, rt, arg_u32(ctx, 1), 1, &sv);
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

void libc_strncpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t dst_addr = arg_u32(ctx, 0);
    const uint32_t n = arg_u32(ctx, 2);
    if (n) {
        uint8_t *dst = byte_ptr(ram, ctx, rt, dst_addr, n);
        uint32_t sv = 0;
        const uint8_t *src = byte_ptr(ram, ctx, rt, arg_u32(ctx, 1), 1, &sv);
        uint32_t i = 0;
        const uint32_t bound = n < sv ? n : sv;
        for (; i < bound && src[i] != 0; ++i)
            dst[i] = src[i];
        if (i < n && i == sv) {
            rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            std::abort();
        }
        if (i < n)
            std::memset(dst + i, 0, n - i);
    }
    ret_u32(ctx, dst_addr);
}

void libc_strlen(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    uint32_t sv = 0;
    const uint8_t *s = byte_ptr(ram, ctx, rt, arg_u32(ctx, 0), 1, &sv);
    const auto *end = static_cast<const uint8_t *>(std::memchr(s, 0, sv));
    if (!end) {
        rt->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    ret_u32(ctx, static_cast<uint32_t>(end - s));
}

void libc_strchr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    const uint32_t s_addr = arg_u32(ctx, 0);
    const uint8_t target = static_cast<uint8_t>(arg_u32(ctx, 1) & 0xffu);
    uint32_t sv = 0;
    const uint8_t *s = byte_ptr(ram, ctx, rt, s_addr, 1, &sv);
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

void libm_sinf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::sin(ctx->f[12]);
}
void libm_cosf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::cos(ctx->f[12]);
}
void libm_tanf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::tan(ctx->f[12]);
}
void libm_sqrtf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::sqrt(ctx->f[12]);
}
void libm_acosf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::acos(ctx->f[12]);
}
void libm_asinf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::asin(ctx->f[12]);
}
void libm_atan2f(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::atan2(ctx->f[12], ctx->f[13]);
}
void libm_atanf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::atan(ctx->f[12]);
}
void libm_floorf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::floor(ctx->f[12]);
}
void libm_fabsf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::fabs(ctx->f[12]);
}
void libm_powf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = std::pow(ctx->f[12], ctx->f[13]);
}

void libgcc_dpadd(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) + arg_f64(ctx, 1));
}
void libgcc_dpsub(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) - arg_f64(ctx, 1));
}
void libgcc_dpmul(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) * arg_f64(ctx, 1));
}
void libgcc_dpdiv(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, arg_f64(ctx, 0) / arg_f64(ctx, 1));
}
void libgcc_dpcmp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0), b = arg_f64(ctx, 1);
    int32_t res = 1;
    if (std::isnan(a) || std::isnan(b))
        res = 1;
    else if (a < b)
        res = -1;
    else if (a == b)
        res = 0;
    ret_u32(ctx, static_cast<uint32_t>(res));
}
void libgcc_litodp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, static_cast<double>(static_cast<int32_t>(arg_u32(ctx, 0))));
}
void libgcc_dptoli(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    int32_t res;
    if (std::isnan(a))
        res = 0;
    else if (a >= 2147483648.0)
        res = 2147483647;
    else if (a <= -2147483648.0)
        res = -2147483647 - 1;
    else
        res = static_cast<int32_t>(a);
    ret_u32(ctx, static_cast<uint32_t>(res));
}
void libgcc_dptoul(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    uint32_t res;
    if (std::isnan(a) || a < 0.0)
        res = 0;
    else if (a >= 4294967296.0)
        res = ~0u;
    else
        res = static_cast<uint32_t>(a);
    ret_u32(ctx, res);
}
void libgcc_dptofp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->f[0] = static_cast<float>(arg_f64(ctx, 0));
}
void libgcc_fptodp(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, static_cast<double>(ctx->f[12]));
}
void libgcc_negdf2(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_u64(ctx, arg_u64(ctx, 0) ^ 0x8000000000000000ull);
}
void libgcc_floatdidf(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ret_f64(ctx, static_cast<double>(static_cast<int64_t>(arg_u64(ctx, 0))));
}
void libgcc_fixdfdi(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    int64_t res;
    if (std::isnan(a))
        res = 0;
    else if (a >= 9223372036854775808.0)
        res = INT64_MAX;
    else if (a <= -9223372036854775808.0)
        res = INT64_MIN;
    else
        res = static_cast<int64_t>(a);
    ret_u64(ctx, static_cast<uint64_t>(res));
}
void libgcc_fixunsdfdi(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const double a = arg_f64(ctx, 0);
    uint64_t res;
    if (std::isnan(a) || a < 0.0)
        res = 0;
    else if (a >= 18446744073709551616.0)
        res = UINT64_MAX;
    else
        res = static_cast<uint64_t>(a);
    ret_u64(ctx, res);
}

} // namespace vu0_lib
