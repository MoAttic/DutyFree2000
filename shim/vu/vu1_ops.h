// SPDX-License-Identifier: GPL-3.0-or-later
// The upper half arithmetic of the VU1: the FMAC combine step, the conversions, CLIP, ABS and the
// outer product pair OPMSUB and OPMULA.
#pragma once
#include "vu/vu1_decode.h"
#include "vu/vu1_simd.h"

namespace vu1x {

/** The second operand source of a flat upper op. */
enum FSrc : uint8_t { SRC_FT, SRC_BC, SRC_I, SRC_Q };
/** The arithmetic kind of a flat upper op. */
enum FOp : uint8_t { FOP_ADD, FOP_SUB, FOP_MUL, FOP_MADD, FOP_MSUB, FOP_MAX, FOP_MIN };

/** The arithmetic kind and the second operand source of one flat upper op. */
struct FlatDesc {
    uint8_t op;
    uint8_t src;
};

constexpr uint32_t kOpsPerFamily = 4u;
constexpr uint32_t kMinMaxSources = 3u;
constexpr int kOuterTerms = 3;
constexpr int kFixedShiftCount = 4;
constexpr double kInt32Max = 2147483647.0;
constexpr double kInt32Min = -2147483648.0;
constexpr float kInt32Limit = 2147483648.0f;
constexpr uint32_t kInt32MaxBits = 0x7FFFFFFFu;
constexpr uint32_t kInt32MinBits = 0x80000000u;
constexpr uint32_t kClipMaskBits = 0xFFFFFFu;
constexpr uint32_t kClipHistoryShift = 6u;
constexpr int kXyzLanes = 7;
/** Move bit n of a three lane mask to bit 2n. */
inline constexpr uint8_t kSpreadLanes[8] = {0, 1, 4, 5, 16, 17, 20, 21};

/** Split a flat upper op into its arithmetic kind and its second operand source. */
constexpr FlatDesc flat_desc(uint8_t u_op) {
    if (u_op <= U_MSUB_Q) {
        return {static_cast<uint8_t>((u_op - 1) / kOpsPerFamily),
                static_cast<uint8_t>((u_op - 1) % kOpsPerFamily)};
    }
    const uint32_t k = static_cast<uint32_t>(u_op - U_MAX_FT);
    return {static_cast<uint8_t>(FOP_MAX + k / kMinMaxSources),
            static_cast<uint8_t>(k % kMinMaxSources)};
}

/** Say whether an arithmetic kind reads the accumulator. */
constexpr bool fop_uses_acc(uint8_t op) {
    return op == FOP_MADD || op == FOP_MSUB;
}

/** Combine the two operands of one FMAC op with the accumulator, as the op asks. */
inline __m128 fop_combine(uint8_t op, __m128 va, __m128 vb, __m128 acc) {
    switch (op) {
    case FOP_ADD:
        return _mm_add_ps(va, vb);
    case FOP_SUB:
        return _mm_sub_ps(va, vb);
    case FOP_MUL:
        return _mm_mul_ps(va, vb);
    case FOP_MADD:
        return _mm_add_ps(acc, _mm_mul_ps(va, vb));
    case FOP_MSUB:
        return _mm_sub_ps(acc, _mm_mul_ps(va, vb));
    case FOP_MAX:
        return _mm_blendv_ps(vb, va, _mm_cmpgt_ps(va, vb));
    default:
        return _mm_blendv_ps(vb, va, _mm_cmplt_ps(va, vb));
    }
}

/** Take the lanes of first that are NaN, then those of second, and the rest from result. */
inline __m128 first_nan(__m128 first, __m128 second, __m128 result) {
    result = _mm_blendv_ps(result, second, _mm_cmpunord_ps(second, second));
    return _mm_blendv_ps(result, first, _mm_cmpunord_ps(first, first));
}

/**
 * Give every NaN lane of an FMAC result the sign of its first NaN operand, in the order acc, va,
 * vb. A compiler may swap the operands of an add or a multiply, and the host then takes the other
 * NaN, so two copies of one op could store values of opposite sign. Every machine of a match must
 * compute the same bits.
 */
inline __m128 pin_nan(uint8_t op, __m128 va, __m128 vb, __m128 acc, __m128 result) {
    if (!fop_uses_acc(op)) {
        return first_nan(va, vb, result);
    }
    return first_nan(acc, first_nan(va, vb, _mm_mul_ps(va, vb)), result);
}

/** Multiply two lanes, taking the NaN of a when both are NaN. */
inline float mul_pinned(float a, float b) {
    return std::isnan(a) ? a : a * b;
}

/** Convert integer lanes to float, scaled down by the fixed point group, into the ft register. */
inline void do_itof(VU1 *v, const DecodedPair &p) {
    if (!p.u_ft || !p.u_dest) {
        return;
    }
    static constexpr float kInvScale[kFixedShiftCount] = {1.0f, 1.0f / 16.0f, 1.0f / 4096.0f,
                                                          1.0f / 32768.0f};
    const __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v->vf[p.u_fs]));
    __m128 f = _mm_cvtepi32_ps(raw);
    if (p.u_bc) {
        f = _mm_mul_ps(f, _mm_set1_ps(kInvScale[p.u_bc]));
    }
    const __m128i out = _mm_castps_si128(f);
    const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v->vf[p.u_ft]));
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[p.u_dest]));
    _mm_storeu_si128(reinterpret_cast<__m128i *>(v->vf[p.u_ft]),
                     p.u_dest == kDestAll ? out : _mm_blendv_epi8(old, out, dmask));
}

/** Convert one float to a saturated fixed point integer with the given shift. */
inline uint32_t fto_int(float f, int shift) {
    const double x = static_cast<double>(f) * static_cast<double>(1 << shift);
    if (x >= kInt32Max) {
        return kInt32MaxBits;
    }
    // A NaN fails every compare. It takes the lower bound, as the SSE conversion gives.
    if (!(x > kInt32Min)) {
        return kInt32MinBits;
    }
    return static_cast<uint32_t>(static_cast<int32_t>(x));
}

/** Convert the float lanes in vf to fixed point integers into ft, with the saturation of the VU. */
inline void do_ftoi_v(VU1 *v, const DecodedPair &p, __m128 vf) {
    if (!p.u_ft || !p.u_dest) {
        return;
    }
    static constexpr int kShift[kFixedShiftCount] = {0, 4, 12, 15};
    static constexpr float kScale[kFixedShiftCount] = {1.0f, 16.0f, 4096.0f, 32768.0f};
    const __m128 scaled = p.u_bc ? _mm_mul_ps(vf, _mm_set1_ps(kScale[p.u_bc])) : vf;
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[p.u_dest]));
    const __m128 in_lo = _mm_cmpge_ps(scaled, _mm_set1_ps(-kInt32Limit));
    const __m128 in_hi = _mm_cmplt_ps(scaled, _mm_set1_ps(kInt32Limit));
    const __m128i ok = _mm_castps_si128(_mm_and_ps(in_lo, in_hi));
    if (__builtin_expect(_mm_testz_si128(_mm_andnot_si128(ok, dmask), dmask), 1)) {
        const __m128i iv = _mm_cvttps_epi32(scaled);
        const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v->vf[p.u_ft]));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(v->vf[p.u_ft]),
                         p.u_dest == kDestAll ? iv : _mm_blendv_epi8(old, iv, dmask));
        return;
    }
    for (int i = 0; i < kLanes; ++i) {
        if (lane_on(p.u_dest, i)) {
            v->vf[p.u_ft][i] = fto_int(vin(v->vf[p.u_fs][i]), kShift[p.u_bc]);
        }
    }
}

/** Convert fs to fixed point into ft, reading fs through the denormal flush. */
inline void do_ftoi(VU1 *v, const DecodedPair &p) {
    if (!p.u_ft || !p.u_dest) {
        return;
    }
    do_ftoi_v(v, p, vin4(v->vf[p.u_fs]));
}

/** Shift the clip flags and add the six comparisons of the x, y and z lanes of vertex against the
 * magnitude of w: the bit 2n for above on axis n, the bit 2n + 1 for below. */
inline void clip_update(VU1 *v, __m128 vertex, float w) {
    const __m128 limit = _mm_set1_ps(std::fabs(w));
    const __m128 negated = _mm_xor_ps(limit, _mm_set1_ps(-0.0f));
    const int above = _mm_movemask_ps(_mm_cmpgt_ps(vertex, limit)) & kXyzLanes;
    const int below = _mm_movemask_ps(_mm_cmplt_ps(vertex, negated)) & kXyzLanes;
    const uint32_t b = uint32_t{kSpreadLanes[above]} | (uint32_t{kSpreadLanes[below]} << 1);
    v->clip = ((v->clip << kClipHistoryShift) | b) & kClipMaskBits;
}

/** Clear the sign of each written lane of fs into ft, as ABS does. */
inline void do_abs(VU1 *v, uint32_t dest, uint32_t fs, uint32_t ft) {
    for (int i = 0; i < kLanes; ++i) {
        if (lane_on(dest, i) && ft) {
            v->vf[ft][i] = v->vf[fs][i] & kAbsMask;
        }
    }
}

/** Compute the outer product terms of fs and ft that OPMSUB and OPMULA use. */
inline void outer_terms(const VU1 *v, uint32_t fs, uint32_t ft, float a[kOuterTerms],
                        float b[kOuterTerms]) {
    a[0] = vin(v->vf[fs][1]);
    a[1] = vin(v->vf[fs][2]);
    a[2] = vin(v->vf[fs][0]);
    b[0] = vin(v->vf[ft][2]);
    b[1] = vin(v->vf[ft][0]);
    b[2] = vin(v->vf[ft][1]);
}

/** Run OPMSUB: fd.xyz is ACC.xyz minus the outer product, and the flags follow. */
inline void do_opmsub(VU1 *v, uint32_t fs, uint32_t ft, uint32_t fd) {
    float a[kOuterTerms], b[kOuterTerms];
    outer_terms(v, fs, ft, a, b);
    uint32_t mac = 0, out[kOuterTerms];
    for (int i = 0; i < kOuterTerms; ++i) {
        out[i] = norm(vin(v->acc[i]) - mul_pinned(a[i], b[i]), i, mac);
    }
    if (fd) {
        for (int i = 0; i < kOuterTerms; ++i) {
            v->vf[fd][i] = out[i];
        }
    }
    flags_after(v, mac);
}

/** Run OPMULA: ACC.xyz is the outer product of fs and ft, and the flags follow. */
inline void do_opmula(VU1 *v, uint32_t fs, uint32_t ft) {
    float a[kOuterTerms], b[kOuterTerms];
    outer_terms(v, fs, ft, a, b);
    uint32_t mac = 0;
    for (int i = 0; i < kOuterTerms; ++i) {
        v->acc[i] = norm(mul_pinned(a[i], b[i]), i, mac);
    }
    flags_after(v, mac);
}

} // namespace vu1x
