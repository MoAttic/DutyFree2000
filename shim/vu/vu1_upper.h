// SPDX-License-Identifier: GPL-3.0-or-later
// The upper half of the VU1 interpreter. The flat FMAC ops run through one template per op, picked
// by a switch. The special upper ops, the outer products, the conversions, ABS and CLIP, have a
// handler each. The state tracks clean registers so repeated reads skip the denormal flush. A
// compiled pair holds a constant op, so the switch folds to its handler.
#pragma once
#include "vu/vu1_exec.h"
#include "vu/vu1_ops.h"

namespace vu1x {

/** Settle the flags of a clean FMAC result: later when the sticky Z and S bits are already set,
 * else now. */
[[gnu::always_inline]] inline void settle_clean_flags(InterpState &s, __m128 vres, uint32_t dest) {
    if (__builtin_expect(s.sticky_zs, 1)) {
        s.pending_vres = vres;
        s.pending_dest = dest;
        s.flags_pending = true;
        return;
    }
    fast_flags(s.v, vres, dest);
    s.flags_pending = false;
    s.status_written();
}

/**
 * Store the result of a flat op. A result with only zero and normal lanes is stored as it is, and
 * its flags are deferred when the sticky Z and S bits are already set. Any other result is pinned
 * by pin and normalised lane by lane.
 */
template <class Pin>
[[gnu::always_inline]] inline void store_flat_result(InterpState &s, const DecodedPair &p,
                                                     __m128 vres, bool is_fmac, Pin pin) {
    VU1 *v = s.v;
    const bool to_acc = (p.pflags & PF_U_ACC) != 0;
    uint32_t *d = to_acc ? v->acc : v->vf[p.u_fd];
    const Store st{p.u_dest, d, to_acc || p.u_fd != 0};
    const __m128i bits = _mm_castps_si128(vres);
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[p.u_dest]));
    if (__builtin_expect(!_mm_testz_si128(special_lanes(bits), dmask), 0)) {
        norm4_store_slow(v, pin(vres), st, is_fmac);
        if (is_fmac) {
            s.flags_pending = false;
            s.status_written();
        }
    } else {
        if (st.write_dst) {
            store_dest(st, bits, dmask);
        }
        if (is_fmac) {
            settle_clean_flags(s, vres, p.u_dest);
        }
    }
    if (p.u_dest != kDestAll) {
        return;
    }
    if (to_acc) {
        s.acc_clean = 1u;
    } else if (p.u_fd) {
        s.vf_clean |= 1u << p.u_fd;
    }
}

/** Load the broadcast operand of a BC op, skipping the flush when the register is clean. */
inline __m128 load_broadcast(InterpState &s, const DecodedPair &p) {
    return _mm_set1_ps(s.lane_in(p.u_ft, p.u_bc));
}

/** Run one flat FMAC, MAX or MIN op, chosen by the template parameter. */
template <uint8_t Op> inline void upper_flat(InterpState &s, const DecodedPair &p) {
    constexpr FlatDesc d = flat_desc(Op);
    const __m128 va = s.load_vf(p.u_fs);
    __m128 vb;
    if constexpr (d.src == SRC_FT) {
        vb = s.load_vf(p.u_ft);
    } else if constexpr (d.src == SRC_BC) {
        vb = load_broadcast(s, p);
    } else {
        vb = _mm_set1_ps(d.src == SRC_I ? s.v->i_reg : s.v->q);
    }
    __m128 acc = _mm_setzero_ps();
    if constexpr (fop_uses_acc(d.op)) {
        acc = s.load_acc();
    }
    store_flat_result(s, p, fop_combine(d.op, va, vb, acc), Op <= U_MSUB_Q, [&](__m128 r) {
        if constexpr (Op <= U_MSUB_Q) {
            return pin_nan(flat_desc(Op).op, va, vb, acc, r);
        } else {
            return r;
        }
    });
}

/** Run OPMSUB and drop the deferred flags it overwrites. */
inline void upper_opmsub(InterpState &s, const DecodedPair &p) {
    do_opmsub(s.v, p.u_fs, p.u_ft, p.u_fd);
    s.flags_pending = false;
    s.status_written();
}

/** Run OPMULA and drop the deferred flags it overwrites. */
inline void upper_opmula(InterpState &s, const DecodedPair &p) {
    do_opmula(s.v, p.u_fs, p.u_ft);
    s.flags_pending = false;
    s.status_written();
}

/** Run ITOF, which leaves a full write clean. */
inline void upper_itof(InterpState &s, const DecodedPair &p) {
    do_itof(s.v, p);
    if (p.u_ft && p.u_dest == kDestAll) {
        s.vf_clean |= 1u << p.u_ft;
    }
}

/** Run FTOI, whose integer result is not a clean float. */
inline void upper_ftoi(InterpState &s, const DecodedPair &p) {
    if (!p.u_ft || !p.u_dest) {
        return;
    }
    do_ftoi_v(s.v, p, s.load_vf(p.u_fs));
    s.vf_clean &= ~(1u << p.u_ft);
}

/** Run ABS, which stays clean when the source was clean and every lane was written. */
inline void upper_abs(InterpState &s, const DecodedPair &p) {
    if (!p.u_ft || !p.u_dest) {
        return;
    }
    do_abs(s.v, p.u_dest, p.u_fs, p.u_ft);
    const uint32_t ft_bit = 1u << p.u_ft;
    if (!(s.vf_clean & (1u << p.u_fs))) {
        s.vf_clean &= ~ft_bit;
    } else if (p.u_dest == kDestAll) {
        s.vf_clean |= ft_bit;
    }
}

/** Run CLIP, reading the vertex and the clip limit through the clean register shortcut. */
inline void upper_clip(InterpState &s, const DecodedPair &p) {
    clip_update(s.v, s.load_vf(p.u_fs), s.lane_in(p.u_ft, kLastLane));
}

/** Run an ADD or SUB op and report true, or report false for any other. */
[[gnu::always_inline, gnu::flatten]] inline bool upper_add_sub(InterpState &s,
                                                               const DecodedPair &p) {
    switch (p.u_op) {
    case U_ADD_FT:
        upper_flat<U_ADD_FT>(s, p);
        return true;
    case U_ADD_BC:
        upper_flat<U_ADD_BC>(s, p);
        return true;
    case U_ADD_I:
        upper_flat<U_ADD_I>(s, p);
        return true;
    case U_ADD_Q:
        upper_flat<U_ADD_Q>(s, p);
        return true;
    case U_SUB_FT:
        upper_flat<U_SUB_FT>(s, p);
        return true;
    case U_SUB_BC:
        upper_flat<U_SUB_BC>(s, p);
        return true;
    case U_SUB_I:
        upper_flat<U_SUB_I>(s, p);
        return true;
    case U_SUB_Q:
        upper_flat<U_SUB_Q>(s, p);
        return true;
    default:
        return false;
    }
}

/** Run a MUL or MADD op and report true, or report false for any other. */
[[gnu::always_inline, gnu::flatten]] inline bool upper_mul_madd(InterpState &s,
                                                                const DecodedPair &p) {
    switch (p.u_op) {
    case U_MUL_FT:
        upper_flat<U_MUL_FT>(s, p);
        return true;
    case U_MUL_BC:
        upper_flat<U_MUL_BC>(s, p);
        return true;
    case U_MUL_I:
        upper_flat<U_MUL_I>(s, p);
        return true;
    case U_MUL_Q:
        upper_flat<U_MUL_Q>(s, p);
        return true;
    case U_MADD_FT:
        upper_flat<U_MADD_FT>(s, p);
        return true;
    case U_MADD_BC:
        upper_flat<U_MADD_BC>(s, p);
        return true;
    case U_MADD_I:
        upper_flat<U_MADD_I>(s, p);
        return true;
    case U_MADD_Q:
        upper_flat<U_MADD_Q>(s, p);
        return true;
    default:
        return false;
    }
}

/** Run an MSUB, MAX or MIN op and report true, or report false for any other. */
[[gnu::always_inline, gnu::flatten]] inline bool upper_msub_minmax(InterpState &s,
                                                                   const DecodedPair &p) {
    switch (p.u_op) {
    case U_MSUB_FT:
        upper_flat<U_MSUB_FT>(s, p);
        return true;
    case U_MSUB_BC:
        upper_flat<U_MSUB_BC>(s, p);
        return true;
    case U_MSUB_I:
        upper_flat<U_MSUB_I>(s, p);
        return true;
    case U_MSUB_Q:
        upper_flat<U_MSUB_Q>(s, p);
        return true;
    case U_MAX_FT:
        upper_flat<U_MAX_FT>(s, p);
        return true;
    case U_MAX_BC:
        upper_flat<U_MAX_BC>(s, p);
        return true;
    case U_MAX_I:
        upper_flat<U_MAX_I>(s, p);
        return true;
    case U_MIN_FT:
        upper_flat<U_MIN_FT>(s, p);
        return true;
    case U_MIN_BC:
        upper_flat<U_MIN_BC>(s, p);
        return true;
    case U_MIN_I:
        upper_flat<U_MIN_I>(s, p);
        return true;
    default:
        return false;
    }
}

/** Run an outer product, conversion, ABS or CLIP op, or report false. */
[[gnu::always_inline, gnu::flatten]] inline bool upper_special(InterpState &s,
                                                               const DecodedPair &p) {
    switch (p.u_op) {
    case U_OPMSUB:
        upper_opmsub(s, p);
        return true;
    case U_OPMULA:
        upper_opmula(s, p);
        return true;
    case U_ITOF:
        upper_itof(s, p);
        return true;
    case U_FTOI:
        upper_ftoi(s, p);
        return true;
    case U_ABS:
        upper_abs(s, p);
        return true;
    case U_CLIP:
        upper_clip(s, p);
        return true;
    default:
        return false;
    }
}

/**
 * Run the upper half of one decoded pair. Switches, not a table of pointers: every handler inlines
 * into the run loop, which keeps the state in host registers, and a constant op folds away.
 */
[[gnu::always_inline, gnu::flatten]] inline void interp_upper(InterpState &s,
                                                              const DecodedPair &p) {
    if (p.u_op == U_NOP) {
        return;
    }
    if (!upper_add_sub(s, p) && !upper_mul_madd(s, p) && !upper_msub_minmax(s, p)) {
        (void)upper_special(s, p);
    }
}

} // namespace vu1x
