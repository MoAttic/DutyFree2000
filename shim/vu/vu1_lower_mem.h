// SPDX-License-Identifier: GPL-3.0-or-later
// The lower half memory and register move ops of the VU1: quad word loads and stores, the integer
// loads and stores, and the register moves. Each handler is a template over the environment, so
// the interpreter and the reference path run the same code. The environment supplies the
// registers, the VU data memory, the snapshot the lower half reads, and the clean tracking hooks.
#pragma once
#include "vu/vu1_decode.h"
#include "vu/vu1_simd.h"

namespace vu1x {

constexpr uint32_t kIntRegBits = 0xFFFFu;
constexpr uint32_t kFtLaneShift = 2u;

/** Return the integer register number held in the fs field of a lower half. */
inline uint32_t reg_is(const DecodedPair &p) {
    return p.l_fs & kIntRegMask;
}

/** Return the integer register number held in the ft field of a lower half. */
inline uint32_t reg_it(const DecodedPair &p) {
    return p.l_ft & kIntRegMask;
}

/** Return the lane of fs that a divide or move selects from the dest field. */
inline uint32_t lane_fs(const DecodedPair &p) {
    return p.l_dest & kLaneSelMask;
}

/** Return the lane of ft that a divide selects from the dest field. */
inline uint32_t lane_ft(const DecodedPair &p) {
    return (p.l_dest >> kFtLaneShift) & kLaneSelMask;
}

/** Return the sign extended 11 bit immediate of a pair as an address offset. */
inline uint32_t offset11(const DecodedPair &p) {
    return static_cast<uint32_t>(static_cast<int32_t>(p.l_imm11));
}

/** Copy the lanes the dest mask selects from src to dst, which do not partly overlap. */
inline void copy_dest_lanes(uint32_t *dst, const uint32_t *src, uint32_t dest) {
    __m128i lanes = _mm_loadu_si128(reinterpret_cast<const __m128i *>(src));
    if (dest != kDestAll) {
        const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i *>(dst));
        const __m128i mask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[dest]));
        lanes = _mm_blendv_epi8(old, lanes, mask);
    }
    _mm_storeu_si128(reinterpret_cast<__m128i *>(dst), lanes);
}

/** Load the lanes of a quad word from memory into the ft register, unless ft is zero or dest empty.
 */
template <class E> inline void load_quad(E &e, const DecodedPair &p, const uint32_t *src) {
    if (!p.l_ft || !p.l_dest) {
        return;
    }
    copy_dest_lanes(e.vu().vf[p.l_ft], src, p.l_dest);
    e.vf_loaded(p.l_ft);
}

/** Run LQ: load a quad word at is plus the immediate into ft. */
template <class E> inline void lower_lq(E &e, const DecodedPair &p) {
    load_quad(e, p, e.mem(e.vi(reg_is(p)) + offset11(p)));
}

/** Run SQ: store fs at it plus the immediate. */
template <class E> inline void lower_sq(E &e, const DecodedPair &p) {
    copy_dest_lanes(e.mem(e.vi(reg_it(p)) + offset11(p)), e.fs_vec(p), p.l_dest);
}

/** Run LQI: load a quad word at is into ft, then increment is. */
template <class E> inline void lower_lqi(E &e, const DecodedPair &p) {
    const uint32_t is = reg_is(p);
    load_quad(e, p, e.mem(e.vi(is)));
    e.set_vi(is, e.vi(is) + 1u);
}

/** Run SQI: store fs at it, then increment it. */
template <class E> inline void lower_sqi(E &e, const DecodedPair &p) {
    const uint32_t it = reg_it(p);
    copy_dest_lanes(e.mem(e.vi(it)), e.fs_vec(p), p.l_dest);
    e.set_vi(it, e.vi(it) + 1u);
}

/** Run LQD: decrement is, then load a quad word at is into ft. */
template <class E> inline void lower_lqd(E &e, const DecodedPair &p) {
    const uint32_t is = reg_is(p);
    e.set_vi(is, e.vi(is) - 1u);
    load_quad(e, p, e.mem(e.vi(is)));
}

/** Run SQD: decrement it, then store fs at it. */
template <class E> inline void lower_sqd(E &e, const DecodedPair &p) {
    const uint32_t it = reg_it(p);
    e.set_vi(it, e.vi(it) - 1u);
    copy_dest_lanes(e.mem(e.vi(it)), e.fs_vec(p), p.l_dest);
}

/** Load the integer register it from each written lane of m, so the last written lane wins. */
template <class E> inline void load_int_lanes(E &e, const DecodedPair &p, const uint32_t *m) {
    for (int i = 0; i < kLanes; ++i) {
        if (lane_on(p.l_dest, i)) {
            e.set_vi(reg_it(p), m[i]);
        }
    }
}

/** Store the integer register it into each written lane of m. */
template <class E> inline void store_int_lanes(E &e, const DecodedPair &p, uint32_t *m) {
    for (int i = 0; i < kLanes; ++i) {
        if (lane_on(p.l_dest, i)) {
            m[i] = e.vi(reg_it(p));
        }
    }
}

/** Run ILW: load an integer from the lane of the quad word at is plus the immediate. */
template <class E> inline void lower_ilw(E &e, const DecodedPair &p) {
    load_int_lanes(e, p, e.mem(e.vi(reg_is(p)) + offset11(p)));
}

/** Run ISW: store an integer into the lanes of the quad word at is plus the immediate. */
template <class E> inline void lower_isw(E &e, const DecodedPair &p) {
    store_int_lanes(e, p, e.mem(e.vi(reg_is(p)) + offset11(p)));
}

/** Run ILWR: load an integer from the lane of the quad word at is. */
template <class E> inline void lower_ilwr(E &e, const DecodedPair &p) {
    load_int_lanes(e, p, e.mem(e.vi(reg_is(p))));
}

/** Run ISWR: store an integer into the lanes of the quad word at is. */
template <class E> inline void lower_iswr(E &e, const DecodedPair &p) {
    store_int_lanes(e, p, e.mem(e.vi(reg_is(p))));
}

/** Run MOVE: copy the written lanes of fs into ft. */
template <class E> inline void lower_move(E &e, const DecodedPair &p) {
    if (!p.l_ft || !p.l_dest) {
        return;
    }
    copy_dest_lanes(e.vu().vf[p.l_ft], e.fs_vec(p), p.l_dest);
    e.vf_moved(p);
}

/** Run MR32: rotate the lanes of fs by one and copy the written lanes into ft. */
template <class E> inline void lower_mr32(E &e, const DecodedPair &p) {
    if (!p.l_ft || !p.l_dest) {
        return;
    }
    const uint32_t *fs = e.fs_vec(p);
    const uint32_t t[kLanes] = {fs[1], fs[2], fs[kLastLane], fs[0]};
    copy_dest_lanes(e.vu().vf[p.l_ft], t, p.l_dest);
    e.vf_moved(p);
}

/** Run MFIR: sign extend the integer register is into the written lanes of ft. */
template <class E> inline void lower_mfir(E &e, const DecodedPair &p) {
    if (!p.l_ft || !p.l_dest) {
        return;
    }
    const uint32_t val =
        static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(e.vi(reg_is(p)))));
    const uint32_t t[kLanes] = {val, val, val, val};
    copy_dest_lanes(e.vu().vf[p.l_ft], t, p.l_dest);
    e.vf_loaded(p.l_ft);
}

/** Run MTIR: move one lane of fs into the integer register it. */
template <class E> inline void lower_mtir(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.fs_vec(p)[lane_fs(p)] & kIntRegBits);
}

/** Run a load or store and report true, or report false for any other op. */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline bool run_lower_memory(E &e, const DecodedPair &p) {
    switch (p.l_op) {
    case L_LQ:
        lower_lq(e, p);
        return true;
    case L_SQ:
        lower_sq(e, p);
        return true;
    case L_LQI:
        lower_lqi(e, p);
        return true;
    case L_SQI:
        lower_sqi(e, p);
        return true;
    case L_LQD:
        lower_lqd(e, p);
        return true;
    case L_SQD:
        lower_sqd(e, p);
        return true;
    case L_ILW:
        lower_ilw(e, p);
        return true;
    case L_ISW:
        lower_isw(e, p);
        return true;
    case L_ILWR:
        lower_ilwr(e, p);
        return true;
    case L_ISWR:
        lower_iswr(e, p);
        return true;
    default:
        return false;
    }
}

/** Run a register move and report true, or report false for any other op. */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline bool run_lower_moves(E &e, const DecodedPair &p) {
    switch (p.l_op) {
    case L_MOVE:
        lower_move(e, p);
        return true;
    case L_MR32:
        lower_mr32(e, p);
        return true;
    case L_MFIR:
        lower_mfir(e, p);
        return true;
    case L_MTIR:
        lower_mtir(e, p);
        return true;
    default:
        return false;
    }
}

} // namespace vu1x
