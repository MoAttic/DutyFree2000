// SPDX-License-Identifier: GPL-3.0-or-later
// The lower half flag, divider, random and unit ops of the VU1: the clip, status and MAC flag
// reads and writes, DIV, SQRT and RSQRT, the R register, MFP and the elementary function unit.
// Each handler is a template over the environment, which holds the flag snapshots of the pair.
#pragma once
#include "sys/sys_report.h"
#include "vu/vu1_efu.h"
#include "vu/vu1_lower_int.h"
#include <cstdio>

namespace vu1x {

inline constexpr uint32_t kRandomTapLow = 4u;
inline constexpr uint32_t kRandomTapHigh = 22u;
inline constexpr int kReportLimit = 10;
inline constexpr uint32_t kClipMask = 0xFFFFFFu;
inline constexpr uint32_t kStatusImmMask = 0xFFFu;
inline constexpr uint32_t kLowStatusMask = 0x3Fu;

/** Return the 12 bit flag immediate of a pair. */
inline uint32_t flag_imm12(const DecodedPair &p) {
    return p.l_imm15 & kStatusImmMask;
}

/** Run FCEQ: vi01 is one when the clip flags equal the 24 bit immediate. */
template <class E> inline void lower_fceq(E &e, const DecodedPair &) {
    e.set_vi(1, (e.clip_snap() & kClipMask) == (e.lo() & kClipMask));
}

/** Run FCSET: write the 24 bit immediate to the clip flags. */
template <class E> inline void lower_fcset(E &e, const DecodedPair &) {
    e.vu().clip = e.lo() & kClipMask;
}

/** Run FCAND: vi01 is one when the clip flags and the immediate share a bit. */
template <class E> inline void lower_fcand(E &e, const DecodedPair &) {
    e.set_vi(1, (e.clip_snap() & (e.lo() & kClipMask)) != 0);
}

/** Run FCOR: vi01 is one when the clip flags or the immediate set all 24 bits. */
template <class E> inline void lower_fcor(E &e, const DecodedPair &) {
    e.set_vi(1, ((e.clip_snap() | (e.lo() & kClipMask)) & kClipMask) == kClipMask);
}

/** Run FCGET: read the low 12 clip flags into it. */
template <class E> inline void lower_fcget(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.clip_snap() & kStatusImmMask);
}

/** Run FSEQ: it is one when the status flags equal the immediate. */
template <class E> inline void lower_fseq(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), (e.status_snap() & kStatusImmMask) == flag_imm12(p));
}

/** Run FSSET: replace the sticky status bits with the immediate. */
template <class E> inline void lower_fsset(E &e, const DecodedPair &p) {
    e.flags_sync();
    VU1 &v = e.vu();
    v.status = (v.status & kLowStatusMask) | (p.l_imm15 & kStickyStatus);
    e.status_written();
}

/** Run FSAND: it is the status flags and the immediate. */
template <class E> inline void lower_fsand(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.status_snap() & flag_imm12(p));
}

/** Run FSOR: it is the status flags or the immediate. */
template <class E> inline void lower_fsor(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.status_snap() | flag_imm12(p));
}

/** Run FMEQ: it is one when the MAC flags equal is. */
template <class E> inline void lower_fmeq(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.mac_snap() == e.vi(reg_is(p)));
}

/** Run FMAND: it is the MAC flags and is. */
template <class E> inline void lower_fmand(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.mac_snap() & e.vi(reg_is(p)));
}

/** Run FMOR: it is the MAC flags or is. */
template <class E> inline void lower_fmor(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.mac_snap() | e.vi(reg_is(p)));
}

/** Run DIV: divide one lane of fs by one lane of ft into Q. */
template <class E> inline void lower_div(E &e, const DecodedPair &p) {
    e.flags_sync();
    q_divide(&e.vu(), vin(e.fs_vec(p)[lane_fs(p)]), vin(e.ft_vec(p)[lane_ft(p)]));
}

/** Run SQRT: take the square root of one lane of ft into Q. */
template <class E> inline void lower_sqrt(E &e, const DecodedPair &p) {
    e.flags_sync();
    q_sqrt(&e.vu(), vin(e.ft_vec(p)[lane_ft(p)]));
}

/** Run RSQRT: divide one lane of fs by the square root of one lane of ft into Q. */
template <class E> inline void lower_rsqrt(E &e, const DecodedPair &p) {
    e.flags_sync();
    q_rsqrt(&e.vu(), vin(e.fs_vec(p)[lane_fs(p)]), vin(e.ft_vec(p)[lane_ft(p)]));
}

/** Write the R register into the written lanes of ft. */
template <class E> inline void write_r_lanes(E &e, const DecodedPair &p) {
    if (!p.l_ft || !p.l_dest) {
        return;
    }
    const uint32_t r = e.vu().r;
    const uint32_t t[kLanes] = {r, r, r, r};
    copy_dest_lanes(e.vu().vf[p.l_ft], t, p.l_dest);
    e.vf_random(p.l_ft, p.l_dest);
}

/** Run RNEXT: step the random generator and write it to ft. */
template <class E> inline void lower_rnext(E &e, const DecodedPair &p) {
    uint32_t &r = e.vu().r;
    const uint32_t x = ((r >> kRandomTapLow) ^ (r >> kRandomTapHigh)) & 1u;
    r = kOneBits | (((r << 1) | x) & kMantissaMask);
    write_r_lanes(e, p);
}

/** Run RGET: write the R register to ft. */
template <class E> inline void lower_rget(E &e, const DecodedPair &p) {
    write_r_lanes(e, p);
}

/** Run RINIT: seed R from one lane of fs. */
template <class E> inline void lower_rinit(E &e, const DecodedPair &p) {
    e.vu().r = kOneBits | (e.fs_vec(p)[lane_fs(p)] & kMantissaMask);
}

/** Run RXOR: xor R with one lane of fs. */
template <class E> inline void lower_rxor(E &e, const DecodedPair &p) {
    e.vu().r = kOneBits | ((e.vu().r ^ e.fs_vec(p)[lane_fs(p)]) & kMantissaMask);
}

/** Run MFP: write the P register to the written lanes of ft. */
template <class E> inline void lower_mfp(E &e, const DecodedPair &p) {
    if (!p.l_ft || !p.l_dest) {
        return;
    }
    const uint32_t pb = fb(e.vu().p);
    const uint32_t t[kLanes] = {pb, pb, pb, pb};
    copy_dest_lanes(e.vu().vf[p.l_ft], t, p.l_dest);
    e.vf_loaded(p.l_ft);
}

/** Run an elementary function unit op, chosen by the op11 bits of the immediate. */
template <class E> inline void lower_efu(E &e, const DecodedPair &p) {
    do_efu(&e.vu(), p.l_imm15 & kPairIndexMask, e.fs_vec(p), lane_fs(p));
}

/** Write the report of one unserved lower word, for the first few times only. Kept out of the run
 * loop. */
[[gnu::noinline]] inline void report_unknown(uint32_t lo) {
    static int reported = 0;
    if (reported++ < kReportLimit) {
        dfs_write_text(stderr, "vu1: lower opcode 0x%02x not served (word 0x%08x)\n",
                       lo >> kOpcShift, lo);
    }
}

/** Report an opcode no handler serves. */
template <class E> inline void lower_unknown(E &e, const DecodedPair &) {
    report_unknown(e.lo());
}

/** Run a flag op and report true, or report false for any other op. */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline bool run_lower_flags(E &e, const DecodedPair &p) {
    switch (p.l_op) {
    case L_FCEQ:
        lower_fceq(e, p);
        return true;
    case L_FCSET:
        lower_fcset(e, p);
        return true;
    case L_FCAND:
        lower_fcand(e, p);
        return true;
    case L_FCOR:
        lower_fcor(e, p);
        return true;
    case L_FSEQ:
        lower_fseq(e, p);
        return true;
    case L_FSSET:
        lower_fsset(e, p);
        return true;
    case L_FSAND:
        lower_fsand(e, p);
        return true;
    case L_FSOR:
        lower_fsor(e, p);
        return true;
    case L_FMEQ:
        lower_fmeq(e, p);
        return true;
    case L_FMAND:
        lower_fmand(e, p);
        return true;
    case L_FMOR:
        lower_fmor(e, p);
        return true;
    case L_FCGET:
        lower_fcget(e, p);
        return true;
    default:
        return false;
    }
}

/** Run a divider, random, P or unit op, or report false. */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline bool run_lower_units(E &e, const DecodedPair &p) {
    switch (p.l_op) {
    case L_DIV:
        lower_div(e, p);
        return true;
    case L_SQRT:
        lower_sqrt(e, p);
        return true;
    case L_RSQRT:
        lower_rsqrt(e, p);
        return true;
    case L_RNEXT:
        lower_rnext(e, p);
        return true;
    case L_RGET:
        lower_rget(e, p);
        return true;
    case L_RINIT:
        lower_rinit(e, p);
        return true;
    case L_RXOR:
        lower_rxor(e, p);
        return true;
    case L_MFP:
        lower_mfp(e, p);
        return true;
    case L_EFU:
        lower_efu(e, p);
        return true;
    case L_UNKNOWN_OPC:
        lower_unknown(e, p);
        return true;
    default:
        return false;
    }
}

/**
 * Run the lower half of one decoded pair in environment e. Switches, not a table of pointers, so
 * the handlers inline into the run loop. The empty lower half and the wait ops do nothing.
 */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline void run_lower(E &e, const DecodedPair &p) {
    if (p.l_op == L_NOP) {
        return;
    }
    bool handled = run_lower_memory(e, p) || run_lower_moves(e, p) || run_lower_alu(e, p);
    handled = handled || run_lower_branches(e, p) || run_lower_flags(e, p);
    if (!handled) {
        (void)run_lower_units(e, p);
    }
}

} // namespace vu1x
