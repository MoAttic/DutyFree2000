// SPDX-License-Identifier: GPL-3.0-or-later
// The lower half integer and branch ops of the VU1: the integer ALU, the relative and absolute
// branches, the conditional branches, and the reads of TOP, ITOP and the XGKICK. Each handler is a
// template over the environment, which holds the integer registers and the branch request.
#pragma once
#include "vu/vu1_lower_mem.h"

namespace vu1x {

/** Run IADDIU: it is is plus the unsigned 15 bit immediate. */
template <class E> inline void lower_iaddiu(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.vi(reg_is(p)) + p.l_imm15);
}

/** Run ISUBIU: it is is minus the unsigned 15 bit immediate. */
template <class E> inline void lower_isubiu(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.vi(reg_is(p)) - p.l_imm15);
}

/** Run IADD: id is is plus it. */
template <class E> inline void lower_iadd(E &e, const DecodedPair &p) {
    e.set_vi(p.l_id, e.vi(reg_is(p)) + e.vi(reg_it(p)));
}

/** Run ISUB: id is is minus it. */
template <class E> inline void lower_isub(E &e, const DecodedPair &p) {
    e.set_vi(p.l_id, e.vi(reg_is(p)) - e.vi(reg_it(p)));
}

/** Run IADDI: it is is plus the signed five bit immediate. */
template <class E> inline void lower_iaddi(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), e.vi(reg_is(p)) + offset11(p));
}

/** Run IAND: id is is and it. */
template <class E> inline void lower_iand(E &e, const DecodedPair &p) {
    e.set_vi(p.l_id, e.vi(reg_is(p)) & e.vi(reg_it(p)));
}

/** Run IOR: id is is or it. */
template <class E> inline void lower_ior(E &e, const DecodedPair &p) {
    e.set_vi(p.l_id, e.vi(reg_is(p)) | e.vi(reg_it(p)));
}

/** Run B: branch relative by the immediate. */
template <class E> inline void lower_b(E &e, const DecodedPair &p) {
    e.take_branch(offset11(p), false);
}

/** Run BAL: clear the link register and branch relative. The caller sets the link. */
template <class E> inline void lower_bal(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), 0u);
    e.take_branch(offset11(p), false);
}

/** Run JR and JALR: jump to the absolute address in is. The caller sets the link of JALR. */
template <class E> inline void lower_jump(E &e, const DecodedPair &p) {
    e.take_branch(e.vi(reg_is(p)), true);
}

/** Branch relative when the condition holds. */
template <class E> inline void branch_if(E &e, const DecodedPair &p, bool cond) {
    if (cond) {
        e.take_branch(offset11(p), false);
    }
}

/** Run IBEQ: branch when is equals it. */
template <class E> inline void lower_ibeq(E &e, const DecodedPair &p) {
    branch_if(e, p, e.vi(reg_it(p)) == e.vi(reg_is(p)));
}

/** Run IBNE: branch when is differs from it. */
template <class E> inline void lower_ibne(E &e, const DecodedPair &p) {
    branch_if(e, p, e.vi(reg_it(p)) != e.vi(reg_is(p)));
}

/** Run IBLTZ: branch when is is negative. */
template <class E> inline void lower_ibltz(E &e, const DecodedPair &p) {
    branch_if(e, p, static_cast<int16_t>(e.vi(reg_is(p))) < 0);
}

/** Run IBGTZ: branch when is is positive. */
template <class E> inline void lower_ibgtz(E &e, const DecodedPair &p) {
    branch_if(e, p, static_cast<int16_t>(e.vi(reg_is(p))) > 0);
}

/** Run IBLEZ: branch when is is zero or negative. */
template <class E> inline void lower_iblez(E &e, const DecodedPair &p) {
    branch_if(e, p, static_cast<int16_t>(e.vi(reg_is(p))) <= 0);
}

/** Run IBGEZ: branch when is is zero or positive. */
template <class E> inline void lower_ibgez(E &e, const DecodedPair &p) {
    branch_if(e, p, static_cast<int16_t>(e.vi(reg_is(p))) >= 0);
}

/** Run XTOP: read the VIF1 TOP register into it. */
template <class E> inline void lower_xtop(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), static_cast<uint32_t>(e.vu().top));
}

/** Run XITOP: read the VIF1 ITOP register into it. */
template <class E> inline void lower_xitop(E &e, const DecodedPair &p) {
    e.set_vi(reg_it(p), static_cast<uint32_t>(e.vu().itop));
}

/** Run XGKICK: send the packet at is to the GIF. */
template <class E> inline void lower_xgkick(E &e, const DecodedPair &p) {
    ++e.vu().kicks;
    vu1_xgkick(e.vu().data, e.vi(reg_is(p)));
}

/** Run an integer ALU, TOP, ITOP or XGKICK op, or report false. */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline bool run_lower_alu(E &e, const DecodedPair &p) {
    switch (p.l_op) {
    case L_IADDIU:
        lower_iaddiu(e, p);
        return true;
    case L_ISUBIU:
        lower_isubiu(e, p);
        return true;
    case L_IADD:
        lower_iadd(e, p);
        return true;
    case L_ISUB:
        lower_isub(e, p);
        return true;
    case L_IADDI:
        lower_iaddi(e, p);
        return true;
    case L_IAND:
        lower_iand(e, p);
        return true;
    case L_IOR:
        lower_ior(e, p);
        return true;
    case L_XTOP:
        lower_xtop(e, p);
        return true;
    case L_XITOP:
        lower_xitop(e, p);
        return true;
    case L_XGKICK:
        lower_xgkick(e, p);
        return true;
    default:
        return false;
    }
}

/** Run a branch and report true, or report false for any other op. */
template <class E>
[[gnu::always_inline, gnu::flatten]] inline bool run_lower_branches(E &e, const DecodedPair &p) {
    switch (p.l_op) {
    case L_B:
        lower_b(e, p);
        return true;
    case L_BAL:
        lower_bal(e, p);
        return true;
    case L_JR:
    case L_JALR:
        lower_jump(e, p);
        return true;
    case L_IBEQ:
        lower_ibeq(e, p);
        return true;
    case L_IBNE:
        lower_ibne(e, p);
        return true;
    case L_IBLTZ:
        lower_ibltz(e, p);
        return true;
    case L_IBGTZ:
        lower_ibgtz(e, p);
        return true;
    case L_IBLEZ:
        lower_iblez(e, p);
        return true;
    case L_IBGEZ:
        lower_ibgez(e, p);
        return true;
    default:
        return false;
    }
}

} // namespace vu1x
