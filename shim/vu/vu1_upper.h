// SPDX-License-Identifier: GPL-3.0-or-later
// The upper half of the VU1 interpreter. The flat FMAC ops run through one template per op, picked
// by a table. The special upper ops, the outer products, the conversions, ABS and CLIP, have a
// handler each. The state tracks clean registers so repeated reads skip the denormal flush. The
// table is constexpr, so a compiled pair calls its handler directly.
#pragma once
#include "vu/vu1_exec.h"
#include "vu/vu1_ops.h"
#include <array>
#include <utility>

namespace vu1x {

using UpperFn = void (*)(InterpState &, const DecodedPair &);

/** Store a flat FMAC result, deferring the flags when the sticky Z and S bits are already set. */
inline void store_flat_result(InterpState &s, const DecodedPair &p, __m128 vres, bool is_fmac) {
    VU1 *v = s.v;
    const bool to_acc = (p.pflags & PF_U_ACC) != 0;
    uint32_t *d = to_acc ? v->acc : v->vf[p.u_fd];
    const Store st{p.u_dest, d, to_acc || p.u_fd != 0};
    if (__builtin_expect(is_fmac && s.sticky_zs, 1)) {
        const bool clean = norm4_store_noflags(vres, st);
        if (!clean) {
            norm4_store_slow(v, vres, st, true);
        }
        s.pending_vres = vres;
        s.pending_dest = p.u_dest;
        s.flags_pending = clean;
    } else {
        norm4_store(v, vres, st, is_fmac);
        if (is_fmac) {
            s.flags_pending = false;
            s.status_written();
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
    store_flat_result(s, p, fop_combine(d.op, va, vb, acc), Op <= U_MSUB_Q);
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
    const float xyz[3] = {s.lane_in(p.u_fs, 0), s.lane_in(p.u_fs, 1), s.lane_in(p.u_fs, 2)};
    clip_update(s.v, xyz, s.lane_in(p.u_ft, kLastLane));
}

/** Do nothing, for the empty upper half. */
inline void upper_nop(InterpState &, const DecodedPair &) {}

/** Put the handlers of the flat ops, one instantiation per op, into the table. */
template <std::size_t... I>
constexpr void fill_flat(std::array<UpperFn, U_COUNT> &t, std::index_sequence<I...>) {
    ((t[I + 1] = &upper_flat<static_cast<uint8_t>(I + 1)>), ...);
}

/** Build the dispatch table of upper handlers, indexed by the upper op. */
constexpr std::array<UpperFn, U_COUNT> make_upper_table() {
    std::array<UpperFn, U_COUNT> t{};
    t.fill(&upper_nop);
    fill_flat(t, std::make_index_sequence<U_MIN_I>{});
    t[U_OPMSUB] = &upper_opmsub;
    t[U_OPMULA] = &upper_opmula;
    t[U_ITOF] = &upper_itof;
    t[U_FTOI] = &upper_ftoi;
    t[U_ABS] = &upper_abs;
    t[U_CLIP] = &upper_clip;
    return t;
}

inline constexpr std::array<UpperFn, U_COUNT> kUpperTable = make_upper_table();

/** Run the upper half of one decoded pair through its table handler. */
inline void interp_upper(InterpState &s, const DecodedPair &p) {
    kUpperTable[p.u_op](s, p);
}

} // namespace vu1x
