// SPDX-License-Identifier: GPL-3.0-or-later
// The execution state of the VU1 interpreter: the branch delay sequencer that the interpreter and
// the compiled programs share, and the per run state the instruction families work on. The state
// tracks which registers are known to hold no denormal lane, and it defers the flag updates of the
// fast FMAC path until a flag reader or the end of the run needs them.
#pragma once
#include "vu/vu1_compiled.h"
#include "vu/vu1_decode.h"
#include "vu/vu1_simd.h"

namespace vu1x {

/** What the pair that just ran asked of the program counter. */
struct PairExit {
    bool branch = false;
    bool absolute = false;
    bool ebit = false;
    uint32_t target = 0;
    uint32_t link_reg = 0;
};

/** The branch delay slot and E bit rules, shared by the interpreter and the compiled programs. */
class Sequencer {
  public:
    /** Report whether a branch or an end is in flight, so a straight line pair cannot be skipped.
     */
    bool busy() const {
        return pending_ || end_in_ >= 0;
    }

    /** Advance the pc past one pair and report true when the program ended with that pair. */
    bool step(VU1 *v, uint32_t &pc, const PairExit &x) {
        const bool new_branch = x.branch && !pending_;
        uint32_t new_tgt = 0;
        if (new_branch) {
            new_tgt = x.absolute ? (x.target & kPairIndexMask) : relative_target(pc, x.target);
            if (x.link_reg) {
                v->vi[x.link_reg] = static_cast<uint16_t>(pc + 2);
            }
        }
        if (end_in_ == 0) {
            v->tpc = pending_ ? pend_tgt_ : pc + 1;
            return true;
        }
        if (end_in_ > 0) {
            --end_in_;
        }
        pc = pending_ ? pend_tgt_ : pc + 1;
        pending_ = new_branch;
        pend_tgt_ = new_branch ? new_tgt : pend_tgt_;
        if (x.ebit && end_in_ < 0) {
            end_in_ = 0;
        }
        return false;
    }

  private:
    /** Compute a relative branch target from the pc of the branch and the signed offset. */
    static uint32_t relative_target(uint32_t pc, uint32_t offset) {
        return static_cast<uint32_t>(static_cast<int32_t>(pc) + 1 + static_cast<int32_t>(offset)) &
               kPairIndexMask;
    }

    bool pending_ = false;
    uint32_t pend_tgt_ = 0;
    int end_in_ = -1;
};

/** The state of one interpreter run, and the environment the lower handlers work in. */
struct InterpState {
    __m128 pending_vres;
    alignas(kQuadBytes) uint32_t saved_vf[kLanes] = {};
    VU1 *v;
    uint32_t pc = 0;
    uint32_t vf_clean = 1u;
    uint32_t acc_clean = 0u;
    uint32_t pending_dest = 0;
    uint32_t snap_mac = 0, snap_status = 0, snap_clip = 0;
    uint32_t target = 0;
    bool sticky_zs;
    bool flags_pending = false;
    bool branch = false, absolute = false;

    /** Start a run on machine vu with the sticky flag state it holds. */
    explicit InterpState(VU1 *vu)
        : pending_vres(_mm_setzero_ps()), v(vu), sticky_zs((vu->status & kStickyZs) == kStickyZs) {}

    /** Return the machine the handlers write to. */
    VU1 &vu() const {
        return *v;
    }

    /** Settle the deferred MAC and status flags of the last fast FMAC result. */
    void flush_flags() {
        fast_flags(v, pending_vres, pending_dest);
        flags_pending = false;
    }

    /** Settle the deferred flags only when some are waiting. */
    void flags_sync() {
        if (flags_pending) {
            flush_flags();
        }
    }

    /** Note that the status register changed, so the sticky bit shortcut is recomputed. */
    void status_written() {
        sticky_zs = (v->status & kStickyZs) == kStickyZs;
    }

    /** Read a float register as an operand, skipping the denormal flush when it is known clean. */
    __m128 load_vf(uint32_t r) {
        const uint32_t bit = 1u << r;
        if (__builtin_expect((vf_clean & bit) != 0, 1)) {
            return _mm_load_ps(reinterpret_cast<const float *>(v->vf[r]));
        }
        return vin4_clean_or_mark(v->vf[r], vf_clean, bit);
    }

    /** Read the accumulator as an operand, skipping the denormal flush when it is known clean. */
    __m128 load_acc() {
        if (__builtin_expect(acc_clean != 0, 1)) {
            return _mm_load_ps(reinterpret_cast<const float *>(v->acc));
        }
        return vin4_clean_or_mark(v->acc, acc_clean, 1u);
    }

    /** Read one register lane as an operand, skipping the denormal flush when the register is
     * clean. */
    float lane_in(uint32_t r, int lane) const {
        const uint32_t b = v->vf[r][lane];
        return (vf_clean & (1u << r)) ? bf(b) : vin(b);
    }

    /** Read the lower word of the current pair from micro memory. */
    uint32_t lo() const {
        uint32_t word;
        std::memcpy(&word, v->micro + static_cast<size_t>(pc) * kPairBytes, sizeof word);
        return word;
    }

    /** Read an integer register. */
    uint32_t vi(uint32_t r) const {
        return v->vi[r];
    }

    /** Write an integer register, except vi00 which stays zero. */
    void set_vi(uint32_t r, uint32_t val) {
        if (r) {
            v->vi[r] = static_cast<uint16_t>(val);
        }
    }

    /** Return the quad word of VU1 data memory at the address, wrapped to the memory. */
    uint32_t *mem(uint32_t qa) const {
        return reinterpret_cast<uint32_t *>(v->data +
                                            static_cast<size_t>(qa & kDataQuadMask) * kQuadBytes);
    }

    /** Return the lanes of fs as the lower half sees them, from before the upper half wrote. */
    const uint32_t *fs_vec(const DecodedPair &p) const {
        return (p.pflags & PF_SNAP_FS) ? saved_vf : v->vf[p.l_fs];
    }

    /** Return the lanes of ft as the lower half sees them, from before the upper half wrote. */
    const uint32_t *ft_vec(const DecodedPair &p) const {
        return (p.pflags & PF_SNAP_FT) ? saved_vf : v->vf[p.l_ft];
    }

    /** Return the clip flags from before the pair. Only a pair with PF_SNAP_FLAGS may ask. */
    uint32_t clip_snap() const {
        return snap_clip;
    }

    /** Return the status flags from before the pair, as clip_snap does. */
    uint32_t status_snap() const {
        return snap_status;
    }

    /** Return the MAC flags from before the pair, as clip_snap does. */
    uint32_t mac_snap() const {
        return snap_mac;
    }

    /** Ask for a branch to the target, relative to the pc unless absolute. */
    void take_branch(uint32_t to, bool is_absolute) {
        branch = true;
        target = to;
        if (is_absolute) {
            absolute = true;
        }
    }

    /** Note that a lower op wrote arbitrary lanes into ft. */
    void vf_loaded(uint32_t ft) {
        vf_clean &= ~(1u << ft);
    }

    /** Note that a lower op copied lanes of fs into ft, which keeps clean only when fs was clean.
     */
    void vf_moved(const DecodedPair &p) {
        const uint32_t ft_bit = 1u << p.l_ft;
        if (!(p.pflags & PF_SNAP_FS) && (vf_clean & (1u << p.l_fs))) {
            if (p.l_dest == kDestAll) {
                vf_clean |= ft_bit;
            }
        } else {
            vf_clean &= ~ft_bit;
        }
    }

    /** Note that a lower op wrote the R register into ft, which is a clean float. */
    void vf_random(uint32_t ft, uint32_t dest) {
        if (dest == kDestAll) {
            vf_clean |= 1u << ft;
        }
    }

    /** Prepare the state for one pair: take the snapshots its lower half needs. The branch request
     * is cleared only for a branch pair, the one kind that reads it back. */
    void begin_pair(const DecodedPair &p, uint32_t at) {
        pc = at;
        const uint8_t pf = p.pflags;
        if (__builtin_expect(pf & PF_SNAP_VF, 0)) {
            const uint32_t snap_reg = (pf & PF_SNAP_FS) ? p.l_fs : p.l_ft;
            _mm_store_si128(reinterpret_cast<__m128i *>(saved_vf),
                            _mm_load_si128(reinterpret_cast<const __m128i *>(v->vf[snap_reg])));
        }
        if (__builtin_expect(pf & PF_SNAP_FLAGS, 0)) {
            flags_sync();
            snap_mac = v->mac;
            snap_status = v->status;
            snap_clip = v->clip;
        }
        if (__builtin_expect(pf & PF_IBIT, 0)) {
            v->i_reg = vin(lo());
        }
        if (__builtin_expect(pf & PF_BRANCH, 0)) {
            branch = absolute = false;
            target = 0;
        }
    }
};

/** Reset the registers that read as constants: vf00 is 0, 0, 0, 1 and vi00 is zero. */
inline void reset_constant_registers(VU1 *v) {
    v->vf[0][0] = v->vf[0][1] = v->vf[0][2] = 0;
    v->vf[0][kLastLane] = kOneBits;
    v->vi[0] = 0;
}

/** Run the interpreter from pc for at most max_pairs pairs, with the decoded pairs of the run. */
void interp_execute(VU1 *v, uint32_t pc, uint64_t max_pairs, bool trusted);

/** Run a compiled program from pc for at most max_pairs pairs, which is not zero. */
void execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs, const VU1CompiledProgram &program,
                      bool trusted);

#ifndef VU1_NO_SHIM
/** Run a program the shim vetted: a compiled one when it matches, else the interpreter. */
void run_trusted(VU1 *v, uint32_t pc, uint64_t max_pairs, bool force_interp);
#endif

/** Number of instruction pairs in micro memory. */
inline constexpr uint32_t kPairCount = 2048u;

extern DecodedPair g_decode_cache[kPairCount];
extern uint64_t g_decode_raw[kPairCount];
extern uint8_t g_decode_valid[kPairCount];
#ifndef VU1_NO_SHIM
extern DecodedPair g_trusted_cache[kPairCount];
/** Decode all of micro memory into the trusted cache, for a program the shim already vetted. */
void decode_trusted(const uint8_t *micro);
#endif

} // namespace vu1x
