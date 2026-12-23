// SPDX-License-Identifier: GPL-3.0-or-later
// The pre-decoder of the VU1. One 64 bit instruction pair becomes a compact DecodedPair that the
// interpreter and the reference path both execute. Every function here is constexpr and table
// driven, so a compiled program folds its decode away at build time.
#pragma once
#include "vu/vu1_decode_tables.h"

namespace vu1x {

inline constexpr uint32_t kIBit = 0x80000000u;
inline constexpr uint32_t kEBit = 0x40000000u;
inline constexpr uint32_t kLowerNopWord = 0x8000033Cu;
inline constexpr uint32_t kSpecialOpcode = 0x40u;

inline constexpr uint32_t kOpMask = 0x3Fu;
inline constexpr uint32_t kRegMask = 31u;
inline constexpr uint32_t kDestFieldMask = 0xFu;
inline constexpr uint32_t kGroupMask = 3u;
inline constexpr uint32_t kBcGroupShift = 2u;
inline constexpr uint32_t kDestShift = 21u;
inline constexpr uint32_t kFtShift = 16u;
inline constexpr uint32_t kFsShift = 11u;
inline constexpr uint32_t kFdShift = 6u;
inline constexpr uint32_t kOpcShift = 25u;
inline constexpr uint32_t kOp11Mask = 0x7FFu;
inline constexpr uint32_t kLowSixMask = 0x3Fu;
inline constexpr uint32_t kImm15HighShift = 10u;
inline constexpr uint32_t kImm15HighMask = 0x7800u;
inline constexpr int32_t kImm11SignBit = 0x400;
inline constexpr int32_t kImm11Range = 0x800;
inline constexpr uint32_t kImm5SignBit = 16u;
inline constexpr int32_t kImm5Range = 32;
inline constexpr uint32_t kHighWordShift = 32u;
inline constexpr uint32_t kLoadIntRegMask = 15u;
inline constexpr uint32_t kBalOpcode = 0x21u;
inline constexpr uint32_t kJalrOpcode = 0x25u;

/** Look the upper half up in the tables and return its row. */
constexpr UpperEntry upper_entry(uint32_t hi) {
    const uint32_t op = hi & kOpMask;
    const uint32_t form = (hi >> kFdShift) & kRegMask;
    if (op < kBcOpLimit) {
        return {kBcOps[op >> kBcGroupShift], 0, W_FD};
    }
    if (op < kFirstMidOp + kMidOpCount) {
        return kUpperMid[op - kFirstMidOp];
    }
    if (op < kFirstSpecialOp || form >= kSpecialForms) {
        return {U_NOP, 0, W_NONE};
    }
    return kUpperSpecial[form][op & kGroupMask];
}

/** Decode the upper half of a pair into p and return the register it writes, or 0 for none. */
constexpr uint8_t decode_upper(DecodedPair &p, uint32_t hi) {
    p.u_dest = static_cast<uint8_t>((hi >> kDestShift) & kDestFieldMask);
    p.u_ft = static_cast<uint8_t>((hi >> kFtShift) & kRegMask);
    p.u_fs = static_cast<uint8_t>((hi >> kFsShift) & kRegMask);
    p.u_fd = static_cast<uint8_t>((hi >> kFdShift) & kRegMask);
    p.u_bc = static_cast<uint8_t>(hi & kGroupMask);
    if (hi & kIBit) {
        p.pflags |= PF_IBIT;
    }
    if (hi & kEBit) {
        p.pflags |= PF_EBIT;
    }
    const UpperEntry e = upper_entry(hi);
    p.u_op = e.op;
    p.pflags = static_cast<uint8_t>(p.pflags | e.flags);
    if (e.wreg == W_FD) {
        return p.u_fd;
    }
    return e.wreg == W_FT ? p.u_ft : uint8_t{0};
}

/** Find the row of seeds whose key matches, or return nullptr. */
template <std::size_t N>
constexpr const LowerSeed *find_seed(const LowerSeed (&seeds)[N], uint32_t key) {
    for (const LowerSeed &s : seeds) {
        if (s.key == key) {
            return &s;
        }
    }
    return nullptr;
}

/** Sign extend a five bit immediate. */
constexpr int16_t sign_extend5(uint32_t k) {
    const int32_t v = static_cast<int32_t>(k);
    return static_cast<int16_t>((k & kImm5SignBit) ? v - kImm5Range : v);
}

/** Decode the opcode 0x40 family into p and return the source registers it reads. */
constexpr uint8_t decode_special(DecodedPair &p, uint32_t lo) {
    const uint32_t op11 = lo & kOp11Mask;
    if (const LowerSeed *g = find_seed(kLowSixSeeds, op11 & kLowSixMask)) {
        p.l_op = g->op;
        if (g->op == L_IADDI) {
            p.l_imm11 = sign_extend5((lo >> kFdShift) & kRegMask);
        }
        return R_NONE;
    }
    if (const LowerSeed *s = find_seed(kSpecialSeeds, op11)) {
        p.l_op = s->op;
        return s->reads;
    }
    p.l_op = L_EFU;
    return R_FS;
}

/** Decode the lower half of a pair into p, and return which source registers it reads. */
constexpr uint8_t decode_lower(DecodedPair &p, uint32_t lo) {
    p.l_dest = static_cast<uint8_t>((lo >> kDestShift) & kDestFieldMask);
    p.l_ft = static_cast<uint8_t>((lo >> kFtShift) & kRegMask);
    p.l_fs = static_cast<uint8_t>((lo >> kFsShift) & kRegMask);
    p.l_id = static_cast<uint8_t>((lo >> kFdShift) & kLoadIntRegMask);
    int32_t imm11 = static_cast<int32_t>(lo & kOp11Mask);
    if (imm11 & kImm11SignBit) {
        imm11 -= kImm11Range;
    }
    p.l_imm11 = static_cast<int16_t>(imm11);
    p.l_imm15 =
        static_cast<uint16_t>((lo & kOp11Mask) | ((lo >> kImm15HighShift) & kImm15HighMask));
    const uint32_t opc = lo >> kOpcShift;
    if (opc == kSpecialOpcode) {
        return decode_special(p, lo);
    }
    p.l_op = L_UNKNOWN_OPC;
    if (const LowerSeed *s = find_seed(kLowerSeeds, opc)) {
        p.l_op = s->op;
        p.pflags = static_cast<uint8_t>(p.pflags | s->pflags);
        return s->reads;
    }
    return R_NONE;
}

/** Mark the snapshot hints when the lower half reads the register the upper half writes. */
constexpr void mark_snapshots(DecodedPair &p, uint8_t wreg, uint8_t reads) {
    if (wreg == 0) {
        return;
    }
    if ((reads & R_FS) && p.l_fs == wreg) {
        p.pflags |= PF_SNAP_VF | PF_SNAP_FS;
    }
    if ((reads & R_FT) && p.l_ft == wreg) {
        p.pflags |= PF_SNAP_VF | PF_SNAP_FT;
    }
}

/** Decode a raw 64 bit instruction pair, the lower word first, into a DecodedPair. */
constexpr DecodedPair decode_pair(uint64_t raw) {
    const uint32_t lo = static_cast<uint32_t>(raw);
    const uint32_t hi = static_cast<uint32_t>(raw >> kHighWordShift);
    DecodedPair p{};
    const uint8_t wreg = decode_upper(p, hi);
    if ((hi & kIBit) || lo == kLowerNopWord) {
        return p;
    }
    const uint8_t reads = decode_lower(p, lo);
    mark_snapshots(p, wreg, reads);
    return p;
}

} // namespace vu1x
