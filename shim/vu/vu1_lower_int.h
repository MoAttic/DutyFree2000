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

/** Put the integer, branch and kick handlers into a lower table. */
template <class E> constexpr void fill_int_table(std::array<LowerFn<E>, L_COUNT> &t) {
    t[L_IADDIU] = &lower_iaddiu<E>;
    t[L_ISUBIU] = &lower_isubiu<E>;
    t[L_IADD] = &lower_iadd<E>;
    t[L_ISUB] = &lower_isub<E>;
    t[L_IADDI] = &lower_iaddi<E>;
    t[L_IAND] = &lower_iand<E>;
    t[L_IOR] = &lower_ior<E>;
    t[L_B] = &lower_b<E>;
    t[L_BAL] = &lower_bal<E>;
    t[L_JR] = &lower_jump<E>;
    t[L_JALR] = &lower_jump<E>;
    t[L_IBEQ] = &lower_ibeq<E>;
    t[L_IBNE] = &lower_ibne<E>;
    t[L_IBLTZ] = &lower_ibltz<E>;
    t[L_IBGTZ] = &lower_ibgtz<E>;
    t[L_IBLEZ] = &lower_iblez<E>;
    t[L_IBGEZ] = &lower_ibgez<E>;
    t[L_XTOP] = &lower_xtop<E>;
    t[L_XITOP] = &lower_xitop<E>;
    t[L_XGKICK] = &lower_xgkick<E>;
}

} // namespace vu1x
