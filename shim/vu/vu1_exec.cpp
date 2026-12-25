// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 run entries. An interpreted pair is fetched from a decoded cache and a compiled pair
// comes from its program. Trusted runs fetch from the cache the shim
// filled for the whole micro memory. Checked runs revalidate each pair against the micro word.
#include "vu/vu1_pair.h"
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

/** Fetch the pair at pc and run it. */
template <bool Trusted>
[[gnu::always_inline]] inline const DecodedPair &interp_step(InterpState &s, uint32_t pc) {
    const DecodedPair &p = fetch_pair<Trusted>(s.v, pc);
    run_pair(s, p, pc);
    return p;
}

/** The step of the interpreter's run loop, a type so that it inlines into the loop. */
template <bool Trusted> struct InterpStep {
    [[gnu::always_inline]] const DecodedPair &operator()(InterpState &s, uint32_t pc) const {
        return interp_step<Trusted>(s, pc);
    }
};

/** Interpret one pair a compiled program does not hold, out of the compiled run loop. */
template <bool Trusted>
[[gnu::noinline]] const DecodedPair &step_outside(InterpState &s, uint32_t pc) {
    return interp_step<Trusted>(s, pc);
}

/** The step of the compiled run loop: the pair of the program, or else the interpreter. */
template <bool Trusted> struct CompiledStep {
    const VU1CompiledProgram &program;
    [[gnu::always_inline]] const DecodedPair &operator()(InterpState &s, uint32_t pc) const {
        if (__builtin_expect(pc - program.entry < program.words.size(), 1)) {
            return program.step(s, pc);
        }
        return step_outside<Trusted>(s, pc);
    }
};

} // namespace

// Flatten puts the whole instruction set into the two loops, so the run state stays in host
// registers from one pair to the next.
[[gnu::flatten]] void interp_execute(VU1 *v, uint32_t pc, uint64_t max_pairs, bool trusted) {
    if (max_pairs == 0) {
        v->hit_limit = true;
        v->tpc = pc;
    } else if (trusted) {
        run_loop(v, pc, max_pairs, InterpStep<true>{});
    } else {
        run_loop(v, pc, max_pairs, InterpStep<false>{});
    }
}

void execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs, const VU1CompiledProgram &program,
                      bool trusted) {
    if (trusted) {
        run_loop(v, pc, max_pairs, CompiledStep<true>{program});
    } else {
        run_loop(v, pc, max_pairs, CompiledStep<false>{program});
    }
}

} // namespace vu1x
