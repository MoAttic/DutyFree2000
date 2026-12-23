// SPDX-License-Identifier: GPL-3.0-or-later
// The reference pair of the VU1. A compiled program calls pair for each instruction pair it holds,
// with the two words as template constants, so the decode happens at build time. The reference runs
// the same lower handlers as the interpreter, in the environment of a pair context: the lower half
// reads the registers as they stood before the pair, and nothing is deferred or tracked.
#pragma once
#include "vu/vu1_exec.h"
#include "vu/vu1_lower_sys.h"
#include "vu/vu1_ops.h"

namespace vu1x {

/** The environment of the reference path: a pair context with its snapshots and branch request. */
struct RefEnv {
    VU1PairContext &c;
    uint32_t lo_word;

    /** Return the machine the handlers write to. */
    VU1 &vu() const {
        return *c.v;
    }

    /** Read an integer register, where vi00 reads zero. */
    uint32_t vi(uint32_t r) const {
        return r ? c.v->vi[r & kIntRegMask] : 0u;
    }

    /** Write an integer register, except vi00 which stays zero. */
    void set_vi(uint32_t r, uint32_t val) const {
        if (r) {
            c.v->vi[r & kIntRegMask] = static_cast<uint16_t>(val);
        }
    }

    /** Return the quad word of VU1 data memory at the address, wrapped to the memory. */
    uint32_t *mem(uint32_t qa) const {
        return reinterpret_cast<uint32_t *>(c.v->data +
                                            static_cast<size_t>(qa & kDataQuadMask) * kQuadBytes);
    }

    /** Return the snapshot of fs taken before the pair. */
    const uint32_t *fs_vec(const DecodedPair &p) const {
        return c.snap_vf[p.l_fs];
    }

    /** Return the snapshot of ft taken before the pair. */
    const uint32_t *ft_vec(const DecodedPair &p) const {
        return c.snap_vf[p.l_ft];
    }

    /** Return the clip flags from before the pair. */
    uint32_t clip_snap() const {
        return c.snap_clip;
    }

    /** Return the status flags from before the pair. */
    uint32_t status_snap() const {
        return c.snap_status;
    }

    /** Return the MAC flags from before the pair. */
    uint32_t mac_snap() const {
        return c.snap_mac;
    }

    /** Return the lower word of the pair. */
    uint32_t lo() const {
        return lo_word;
    }

    /** Ask for a branch to the target, which the caller resolves. */
    void take_branch(uint32_t to, bool is_absolute) const {
        c.branch = true;
        c.target = to;
        if (is_absolute) {
            c.absolute = true;
        }
    }

    /** Settle deferred flags. The reference defers nothing. */
    void flags_sync() const {}

    /** Note a status write. The reference keeps no shortcut state. */
    void status_written() const {}

    /** Note a lane load into ft. The reference tracks no clean registers. */
    void vf_loaded(uint32_t) const {}

    /** Note a lane copy into ft. The reference tracks no clean registers. */
    void vf_moved(const DecodedPair &) const {}

    /** Note an R write into ft. The reference tracks no clean registers. */
    void vf_random(uint32_t, uint32_t) const {}
};

/** Run the upper half of a decoded pair on the live registers. */
inline void ref_upper(VU1 *v, const DecodedPair &p) {
    if (p.u_op <= U_MIN_I && p.u_op != U_NOP) {
        fop_flat_reference(v, p);
        return;
    }
    switch (p.u_op) {
    case U_OPMSUB:
        do_opmsub(v, p.u_fs, p.u_ft, p.u_fd);
        return;
    case U_OPMULA:
        do_opmula(v, p.u_fs, p.u_ft);
        return;
    case U_ITOF:
        do_itof(v, p);
        return;
    case U_FTOI:
        do_ftoi(v, p);
        return;
    case U_ABS:
        do_abs(v, p.u_dest, p.u_fs, p.u_ft);
        return;
    case U_CLIP:
        clip_reference(v, p.u_fs, p.u_ft);
        return;
    default:
        return;
    }
}

/** Copy the registers the lower half reads into the snapshots of the context. */
inline void ref_snapshot(VU1PairContext &c, uint32_t lo, uint32_t hi) {
    VU1 *v = c.v;
    const uint32_t opc = lo >> kOpcShift;
    if (!(hi & kIBit) && (opc == 1 || opc == kSpecialOpcode)) {
        const uint32_t fs = (lo >> kFsShift) & kRegMask, ft = (lo >> kFtShift) & kRegMask;
        std::memcpy(c.snap_vf[fs], v->vf[fs], sizeof v->vf[fs]);
        if (ft != fs && opc == kSpecialOpcode) {
            std::memcpy(c.snap_vf[ft], v->vf[ft], sizeof v->vf[ft]);
        }
    }
    c.snap_mac = v->mac;
    c.snap_status = v->status;
    c.snap_clip = v->clip;
    c.branch = false;
    c.absolute = false;
    c.lower_word = lo;
    c.upper_word = hi;
}

/** Run both halves of an already decoded pair, after the snapshots were taken. */
inline void ref_execute(VU1PairContext &c, const DecodedPair &p) {
    const uint32_t lo = c.lower_word, hi = c.upper_word;
    if (hi & kIBit) {
        c.v->i_reg = vin(lo);
    }
    ref_upper(c.v, p);
    if (!(hi & kIBit) && lo != kLowerNopWord) {
        RefEnv env{c, lo};
        run_lower(env, p);
    }
}

/** Describe what the reference pair that just ran asked of the pc. */
inline PairExit ref_exit(const VU1PairContext &c) {
    PairExit x;
    x.branch = c.branch;
    x.absolute = c.absolute;
    x.target = c.target;
    x.ebit = (c.upper_word & kEBit) != 0;
    const uint32_t opc = c.lower_word >> kOpcShift;
    if (opc == kBalOpcode || opc == kJalrOpcode) {
        x.link_reg = (c.lower_word >> kFtShift) & kIntRegMask;
    }
    return x;
}

/** Run one compiled instruction pair. The words are template constants, so the decode folds away.
 */
template <bool Static, uint32_t Lo = 0, uint32_t Hi = 0, uint32_t Upper = 0, uint32_t Form = 0,
          uint32_t Lower = 0, uint32_t Special = 0>
inline void pair(VU1PairContext &c, uint32_t) {
    constexpr DecodedPair p = decode_pair((static_cast<uint64_t>(Hi) << 32) | Lo);
    ref_snapshot(c, Lo, Hi);
    ref_execute(c, p);
}

} // namespace vu1x
