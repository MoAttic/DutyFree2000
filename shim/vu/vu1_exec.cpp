// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 interpreter loop. Each pair is fetched from a decoded cache, its upper half runs on the
// live registers, then its lower half runs from the snapshot taken before the pair. The sequencer
// applies the branch delay slot and the E bit rules. Trusted runs fetch from the cache the shim
// filled for the whole micro memory. Checked runs revalidate each pair against the micro word.
#include "vu/vu1_exec.h"
#include "vu/vu1_lower_sys.h"
#include <cstring>

namespace vu1x {
namespace {

/** Fetch the decoded pair at pc from the trusted cache. */
template <bool Trusted> const DecodedPair &fetch_pair(const VU1 *v, uint32_t pc) {
#ifndef VU1_NO_SHIM
    if constexpr (Trusted) {
        return g_trusted_cache[pc];
    }
#endif
    uint64_t raw;
    std::memcpy(&raw, v->micro + static_cast<size_t>(pc) * kPairBytes, sizeof raw);
    if (__builtin_expect(!g_decode_valid[pc] || g_decode_raw[pc] != raw, 0)) {
        g_decode_cache[pc] = decode_pair(raw);
        g_decode_raw[pc] = raw;
        g_decode_valid[pc] = 1;
    }
    return g_decode_cache[pc];
}

/** Say whether the pair needs no sequencer work: no branch op, no E bit and nothing in flight. */
bool is_straight_line(const DecodedPair &p, const Sequencer &seq) {
    return !(p.pflags & (PF_BRANCH | PF_EBIT)) && !seq.busy();
}

/** Describe what the pair that just ran asked of the pc. */
PairExit exit_of(const InterpState &s, const DecodedPair &p) {
    PairExit x;
    x.branch = s.branch;
    x.absolute = s.absolute;
    x.target = s.target;
    x.ebit = (p.pflags & PF_EBIT) != 0;
    if (p.l_op == L_BAL || p.l_op == L_JALR) {
        x.link_reg = reg_it(p);
    }
    return x;
}

/** Run pairs from pc until the program ends or max_pairs pairs ran. */
template <bool Trusted> void interp_loop(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    InterpState s(v);
    Sequencer seq;
    for (uint64_t n = 0; n < max_pairs; ++n) {
        pc &= kPairIndexMask;
        const DecodedPair &p = fetch_pair<Trusted>(v, pc);
        s.begin_pair(p, pc);
        if (p.u_op) {
            interp_upper(s, p);
        }
        if (p.l_op) {
            run_lower(s, p);
        }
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

} // namespace

void interp_execute(VU1 *v, uint32_t pc, uint64_t max_pairs, bool trusted) {
    v->hit_limit = false;
    if (max_pairs == 0) {
        v->hit_limit = true;
        v->tpc = pc;
        return;
    }
    reset_constant_registers(v);
    if (trusted) {
        interp_loop<true>(v, pc, max_pairs);
    } else {
        interp_loop<false>(v, pc, max_pairs);
    }
}

} // namespace vu1x
