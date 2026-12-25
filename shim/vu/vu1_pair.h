// SPDX-License-Identifier: GPL-3.0-or-later
// One VU1 instruction pair and the run loop. The interpreter and the compiled programs share both,
// so they keep one set of semantics. A compiled program calls pair for each instruction pair it
// holds, with the two words as template constants, so the decode and the dispatch fold away.
#pragma once
#include "vu/vu1_exec.h"
#include "vu/vu1_lower_sys.h"
#include "vu/vu1_upper.h"

namespace vu1x {

/** Run both halves of the decoded pair at pc: the upper half first, then the lower half. */
[[gnu::always_inline]] inline void run_pair(InterpState &s, const DecodedPair &p, uint32_t pc) {
    s.begin_pair(p, pc);
    interp_upper(s, p);
    run_lower(s, p);
}

/** Run one compiled instruction pair and return its decode, which the sequencer reads. Flatten
 * inlines the handlers, so the constant decode folds into each instantiation. */
template <bool Static, uint32_t Lo = 0, uint32_t Hi = 0, uint32_t Upper = 0, uint32_t Form = 0,
          uint32_t Lower = 0, uint32_t Special = 0>
[[gnu::flatten]] const DecodedPair &pair(InterpState &s, uint32_t pc) {
    static constexpr DecodedPair p = decode_pair((static_cast<uint64_t>(Hi) << 32) | Lo);
    run_pair(s, p, pc);
    return p;
}

/** Say whether the pair needs no sequencer work: no branch op, no E bit and nothing in flight. */
inline bool is_straight_line(const DecodedPair &p, const Sequencer &seq) {
    return !(p.pflags & (PF_BRANCH | PF_EBIT)) && !seq.busy();
}

/** Describe what the pair that just ran asked of the pc. */
inline PairExit exit_of(const InterpState &s, const DecodedPair &p) {
    PairExit x;
    x.ebit = (p.pflags & PF_EBIT) != 0;
    if (p.pflags & PF_BRANCH) {
        x.branch = s.branch;
        x.absolute = s.absolute;
        x.target = s.target;
        if (p.l_op == L_BAL || p.l_op == L_JALR) {
            x.link_reg = reg_it(p);
        }
    }
    return x;
}

/** Run pairs from pc until the program ends or max_pairs pairs ran, which is not zero. The step
 * runs the pair at pc and returns its decode. */
template <class Step>
[[gnu::always_inline]] inline void run_loop(VU1 *v, uint32_t pc, uint64_t max_pairs, Step step) {
    v->hit_limit = false;
    reset_constant_registers(v);
    InterpState s(v);
    Sequencer seq;
    for (uint64_t n = 0; n < max_pairs; ++n) {
        pc &= kPairIndexMask;
        const DecodedPair &p = step(s, pc);
        if (__builtin_expect(is_straight_line(p, seq), 1)) {
            ++pc;
            continue;
        }
        if (seq.step(v, pc, exit_of(s, p))) {
            s.flags_sync();
            v->instructions += n + 1;
            return;
        }
    }
    s.flags_sync();
    v->instructions += max_pairs;
    v->hit_limit = true;
    v->tpc = pc;
}

} // namespace vu1x
