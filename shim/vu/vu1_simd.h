// SPDX-License-Identifier: GPL-3.0-or-later
// The float and flag primitives of the VU1 interpreter. Floats follow the VU: no infinity or NaN
// (an overflow gives the largest finite value), a denormal is zero, and the MAC and status flags
// are kept. Every function here is inline so the instruction families can include it freely.
#pragma once
#include "vu/vu1.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#if defined(__aarch64__) || defined(__arm__) || defined(__i386__) || defined(_M_IX86)
#ifndef SIMDE_ENABLE_NATIVE_ALIASES
#define SIMDE_ENABLE_NATIVE_ALIASES
#endif
#include <simde/x86/sse4.1.h>
#else
#include <smmintrin.h>
#endif

/** The state a reference pair needs: the register snapshots the lower half reads, and the branch
 * the lower half asked for. The compiled programs and the reference path share it. */
struct VU1PairContext {
    VU1 *v;
    uint32_t snap_vf[kVu1FloatRegs][kVu1Lanes];
    uint32_t snap_mac, snap_status, snap_clip;
    bool branch, absolute;
    uint32_t target;
    uint32_t upper_word, lower_word;
};

namespace vu1x {

constexpr uint32_t kSignBit = 0x80000000u;
constexpr uint32_t kAbsMask = 0x7FFFFFFFu;
constexpr uint32_t kExpMask = 0x7F800000u;
constexpr uint32_t kMantissaMask = 0x7FFFFFu;
constexpr uint32_t kOneBits = 0x3F800000u;
constexpr uint32_t kMaxFloatBits = 0x7F7FFFFFu;
constexpr uint32_t kDestAll = 0xFu;
constexpr uint32_t kPairIndexMask = 0x7FFu;
constexpr uint32_t kStickyStatus = 0xFC0u;
constexpr uint32_t kStickyZs = 0xC0u;
constexpr uint32_t kInstStatusMask = 0x3Fu;
constexpr uint32_t kDivStatusMask = 0x30u;
constexpr uint32_t kInvalidFlags = 0x10u | 0x400u;
constexpr uint32_t kDivZeroFlags = 0x20u | 0x800u;

constexpr int kLanes = 4;
constexpr int kLastLane = 3;
constexpr uint32_t kLaneSelMask = 3u;
constexpr uint32_t kFloatRegMask = 31u;
constexpr uint32_t kIntRegMask = 15u;
constexpr uint32_t kDataQuadMask = 0x3FFu;
constexpr uint32_t kQuadBytes = 16u;
constexpr uint32_t kBitsPerWord = 32u;
constexpr uint32_t kWordBytes = 4u;
constexpr uint32_t kPairBytes = 8u;
constexpr int32_t kAbsMaskLane = 0x7FFFFFFF;
constexpr int32_t kExpMaskLane = 0x7F800000;
constexpr int32_t kSignBitLane = static_cast<int32_t>(0x80000000u);
constexpr int32_t kDenormLimitLane = 0x00800000;
constexpr int32_t kNormalSpanLane = 0x01000000;
constexpr uint32_t kExpShift = 23u;
constexpr uint32_t kExpFieldMask = 0xFFu;
constexpr uint32_t kExpAllOnes = 255u;
constexpr uint32_t kSignShift = 31u;
constexpr int kMacOverflowBase = 15;
constexpr int kMacUnderflowBase = 11;
constexpr int kMacSignBase = 7;
constexpr int kMacZeroBase = 3;
constexpr uint32_t kMacAll = 0xFFFFu;
constexpr uint32_t kMacZMask = 0xFu;
constexpr uint32_t kMacSMask = 0xF0u;
constexpr uint32_t kMacUMask = 0xF00u;
constexpr uint32_t kMacOMask = 0xF000u;
constexpr uint32_t kMacSignShift = 4u;
constexpr uint32_t kStatusZ = 1u;
constexpr uint32_t kStatusS = 2u;
constexpr uint32_t kStatusU = 4u;
constexpr uint32_t kStatusO = 8u;
constexpr uint32_t kStatusLatchShift = 6u;

alignas(16) inline constexpr uint32_t kDestMask[16][4] = {
    {0u, 0u, 0u, 0u},   {0u, 0u, 0u, ~0u},   {0u, 0u, ~0u, 0u},   {0u, 0u, ~0u, ~0u},
    {0u, ~0u, 0u, 0u},  {0u, ~0u, 0u, ~0u},  {0u, ~0u, ~0u, 0u},  {0u, ~0u, ~0u, ~0u},
    {~0u, 0u, 0u, 0u},  {~0u, 0u, 0u, ~0u},  {~0u, 0u, ~0u, 0u},  {~0u, 0u, ~0u, ~0u},
    {~0u, ~0u, 0u, 0u}, {~0u, ~0u, 0u, ~0u}, {~0u, ~0u, ~0u, 0u}, {~0u, ~0u, ~0u, ~0u},
};
inline constexpr uint8_t kRev4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};

/** The destination of a vector result: the dest mask, the lanes written, and whether to write. */
struct Store {
    uint32_t dest;
    uint32_t *d;
    bool write_dst;
};

/** Reinterpret the bits of a register lane as a float. */
inline float bf(uint32_t b) {
    float f;
    std::memcpy(&f, &b, sizeof f);
    return f;
}

/** Reinterpret a float as the bits of a register lane. */
inline uint32_t fb(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}

/** Read one lane as an input operand: a denormal reads as a signed zero. */
inline float vin(uint32_t b) {
    if (!(b & kExpMask)) {
        b &= kSignBit;
    }
    return bf(b);
}

/** Read four lanes as input operands. Flush each denormal lane to a signed zero. */
inline __m128 vin4(const uint32_t *p) {
    const __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p));
    const __m128i zero_exp =
        _mm_cmpeq_epi32(_mm_and_si128(raw, _mm_set1_epi32(kExpMaskLane)), _mm_setzero_si128());
    const __m128i sign_only = _mm_and_si128(raw, _mm_set1_epi32(kSignBitLane));
    const __m128i cleaned =
        _mm_or_si128(_mm_andnot_si128(zero_exp, raw), _mm_and_si128(zero_exp, sign_only));
    return _mm_castsi128_ps(cleaned);
}

/** Read four aligned lanes as operands and set the clean bit when no lane held a denormal. */
inline __m128 vin4_clean_or_mark(const uint32_t *p, uint32_t &clean_mask, uint32_t bit) {
    const __m128i raw = _mm_load_si128(reinterpret_cast<const __m128i *>(p));
    const __m128i abs_v = _mm_and_si128(raw, _mm_set1_epi32(kAbsMaskLane));
    const __m128i is_denorm =
        _mm_and_si128(_mm_cmpgt_epi32(abs_v, _mm_setzero_si128()),
                      _mm_cmpgt_epi32(_mm_set1_epi32(kDenormLimitLane), abs_v));
    if (__builtin_expect(_mm_testz_si128(is_denorm, is_denorm), 1)) {
        clean_mask |= bit;
        return _mm_castsi128_ps(raw);
    }
    const __m128i sign_only = _mm_and_si128(raw, _mm_set1_epi32(kSignBitLane));
    return _mm_castsi128_ps(
        _mm_or_si128(_mm_andnot_si128(is_denorm, raw), _mm_and_si128(is_denorm, sign_only)));
}

/** Say whether a lane is written by the dest mask, where lane 0 is the x lane. */
inline int lane_on(uint32_t dest, int i) {
    return static_cast<int>((dest >> (kLastLane - i)) & 1u);
}

/** Normalise one result lane to the bits to store and add the flag bits of the lane to mac. */
inline uint32_t norm(float r, int lane, uint32_t &mac) {
    uint32_t b = fb(r);
    const uint32_t e = (b >> kExpShift) & kExpFieldMask;
    if (e == kExpAllOnes) {
        b = (b & kSignBit) | kMaxFloatBits;
        mac |= 1u << (kMacOverflowBase - lane);
    } else if (e == 0u) {
        if (b & kMantissaMask) {
            mac |= 1u << (kMacUnderflowBase - lane);
        }
        b &= kSignBit;
    }
    if (!(b & kAbsMask)) {
        mac |= 1u << (kMacZeroBase - lane);
    }
    if (b >> kSignShift) {
        mac |= 1u << (kMacSignBase - lane);
    }
    return b;
}

/** Settle the MAC and status registers after a result, keeping the sticky status bits. */
inline void flags_after(VU1 *v, uint32_t mac) {
    const uint32_t keep = v->status & kStickyStatus;
    v->mac = mac & kMacAll;
    const uint32_t z = (mac & kMacZMask) ? kStatusZ : 0u, s = (mac & kMacSMask) ? kStatusS : 0u;
    const uint32_t u = (mac & kMacUMask) ? kStatusU : 0u, o = (mac & kMacOMask) ? kStatusO : 0u;
    const uint32_t inst = z | s | u | o;
    v->status = keep | inst | (inst << kStatusLatchShift);
}

/** Normalise and store each written lane one by one, for results with a special lane. */
inline void norm4_store_slow(VU1 *v, __m128 vres, const Store &st, bool flags) {
    alignas(kQuadBytes) float tmp[kLanes];
    _mm_store_ps(tmp, vres);
    uint32_t mac = 0;
    for (int i = 0; i < kLanes; ++i) {
        if (!lane_on(st.dest, i)) {
            continue;
        }
        const uint32_t value = norm(tmp[i], i, mac);
        if (st.write_dst) {
            st.d[i] = value;
        }
    }
    if (flags) {
        flags_after(v, mac);
    }
}

/** Mark the lanes of a result that are neither zero nor a normal float. */
inline __m128i special_lanes(__m128i bi) {
    const __m128i abs_b = _mm_and_si128(bi, _mm_set1_epi32(kAbsMaskLane));
    const __m128i is_zero = _mm_cmpeq_epi32(abs_b, _mm_setzero_si128());
    const __m128i not_normal = _mm_cmpgt_epi32(
        _mm_set1_epi32(kNormalSpanLane), _mm_add_epi32(abs_b, _mm_set1_epi32(kDenormLimitLane)));
    return _mm_andnot_si128(is_zero, not_normal);
}

/** Store the lanes of bi that the dest mask selects and keep the other lanes of d. */
inline void store_dest(const Store &st, __m128i bi, __m128i dmask) {
    if (st.dest == kDestAll) {
        _mm_store_si128(reinterpret_cast<__m128i *>(st.d), bi);
        return;
    }
    const __m128i old = _mm_load_si128(reinterpret_cast<const __m128i *>(st.d));
    _mm_store_si128(reinterpret_cast<__m128i *>(st.d), _mm_blendv_epi8(old, bi, dmask));
}

/** Derive the MAC and status flags of a clean result from its zero and sign lanes. */
inline void fast_flags(VU1 *v, __m128 vres, uint32_t dest) {
    const __m128i bi = _mm_castps_si128(vres);
    const __m128i is_zero =
        _mm_cmpeq_epi32(_mm_and_si128(bi, _mm_set1_epi32(kAbsMaskLane)), _mm_setzero_si128());
    const uint32_t z_bits = kRev4[_mm_movemask_ps(_mm_castsi128_ps(is_zero))] & dest;
    const uint32_t s_bits = kRev4[_mm_movemask_ps(vres)] & dest;
    v->mac = z_bits | (s_bits << kMacSignShift);
    const uint32_t inst = (z_bits ? kStatusZ : 0u) | (s_bits ? kStatusS : 0u);
    v->status = (v->status & kStickyStatus) | inst | (inst << kStatusLatchShift);
}

/** Store a result that has no special lane and report true, or report false and store nothing. */
inline bool norm4_store_noflags(__m128 vres, const Store &st) {
    const __m128i bi = _mm_castps_si128(vres);
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[st.dest]));
    if (__builtin_expect(!_mm_testz_si128(special_lanes(bi), dmask), 0)) {
        return false;
    }
    if (st.write_dst) {
        store_dest(st, bi, dmask);
    }
    return true;
}

/** Store a result vector with the normalising rules and settle the flags when asked. */
inline void norm4_store(VU1 *v, __m128 vres, const Store &st, bool flags) {
    const __m128i bi = _mm_castps_si128(vres);
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[st.dest]));
    if (__builtin_expect(_mm_testz_si128(special_lanes(bi), dmask), 1)) {
        if (st.write_dst) {
            store_dest(st, bi, dmask);
        }
        if (flags) {
            fast_flags(v, vres, st.dest);
        }
        return;
    }
    norm4_store_slow(v, vres, st, flags);
}

} // namespace vu1x
