// SPDX-License-Identifier: GPL-3.0-or-later
// The types of the VU1 pre-decoder: the upper and lower operations, the hints a decoded pair
// carries, and the compact DecodedPair that the interpreter and the reference path execute.
#pragma once
#include <cstddef>
#include <cstdint>

namespace vu1x {

/** The upper half operations. The flat FMAC ops come first, in the order of their families. */
enum UOp : uint8_t {
    U_NOP = 0,
    U_ADD_FT,
    U_ADD_BC,
    U_ADD_I,
    U_ADD_Q,
    U_SUB_FT,
    U_SUB_BC,
    U_SUB_I,
    U_SUB_Q,
    U_MUL_FT,
    U_MUL_BC,
    U_MUL_I,
    U_MUL_Q,
    U_MADD_FT,
    U_MADD_BC,
    U_MADD_I,
    U_MADD_Q,
    U_MSUB_FT,
    U_MSUB_BC,
    U_MSUB_I,
    U_MSUB_Q,
    U_MAX_FT,
    U_MAX_BC,
    U_MAX_I,
    U_MIN_FT,
    U_MIN_BC,
    U_MIN_I,
    U_OPMSUB,
    U_OPMULA,
    U_ITOF,
    U_FTOI,
    U_ABS,
    U_CLIP,
    U_COUNT,
};

/** The lower half operations. */
enum LOp : uint8_t {
    L_NOP = 0,
    L_LQ,
    L_SQ,
    L_ILW,
    L_ISW,
    L_IADDIU,
    L_ISUBIU,
    L_FCEQ,
    L_FCSET,
    L_FCAND,
    L_FCOR,
    L_FSEQ,
    L_FSSET,
    L_FSAND,
    L_FSOR,
    L_FMEQ,
    L_FMAND,
    L_FMOR,
    L_FCGET,
    L_B,
    L_BAL,
    L_JR,
    L_JALR,
    L_IBEQ,
    L_IBNE,
    L_IBLTZ,
    L_IBGTZ,
    L_IBLEZ,
    L_IBGEZ,
    L_IADD,
    L_ISUB,
    L_IADDI,
    L_IAND,
    L_IOR,
    L_MOVE,
    L_MR32,
    L_LQI,
    L_SQI,
    L_LQD,
    L_SQD,
    L_DIV,
    L_SQRT,
    L_RSQRT,
    L_MTIR,
    L_MFIR,
    L_ILWR,
    L_ISWR,
    L_RNEXT,
    L_RGET,
    L_RINIT,
    L_RXOR,
    L_MFP,
    L_XTOP,
    L_XITOP,
    L_XGKICK,
    L_EFU,
    L_UNKNOWN_OPC,
    L_COUNT,
};

/** The hints a decoded pair carries to the execution loop. */
enum PairFlags : uint8_t {
    PF_IBIT = 1u << 0,
    PF_EBIT = 1u << 1,
    PF_U_ACC = 1u << 2,
    PF_SNAP_VF = 1u << 3,
    PF_SNAP_FLAGS = 1u << 4,
    PF_BRANCH = 1u << 5,
    PF_SNAP_FS = 1u << 6,
    PF_SNAP_FT = 1u << 7,
};

inline constexpr std::size_t kPairBytesPacked = 16;

/** A compact 16 byte pre-decoded instruction pair, four pairs to a cache line. */
struct alignas(kPairBytesPacked) DecodedPair {
    uint8_t u_op = 0;
    uint8_t u_dest = 0;
    uint8_t u_fs = 0;
    uint8_t u_ft = 0;
    uint8_t u_fd = 0;
    uint8_t u_bc = 0;
    uint8_t l_op = 0;
    uint8_t l_dest = 0;
    uint8_t l_fs = 0;
    uint8_t l_ft = 0;
    uint8_t l_id = 0;
    uint8_t pflags = 0;
    int16_t l_imm11 = 0;
    uint16_t l_imm15 = 0;
};
static_assert(sizeof(DecodedPair) == kPairBytesPacked);

/** Where an upper half writes its register, as a field of the pair. */
enum WriteReg : uint8_t { W_NONE = 0, W_FD = 1, W_FT = 2 };
/** Which source register a lower half reads from the pre pair snapshot. */
enum ReadBits : uint8_t { R_NONE = 0, R_FS = 1, R_FT = 2, R_BOTH = 3 };

/** One row of the upper decode table. */
struct UpperEntry {
    uint8_t op;
    uint8_t flags;
    uint8_t wreg;
};

/** One row of the lower decode tables, keyed by an opcode or an op11 value. */
struct LowerSeed {
    uint32_t key;
    uint8_t op;
    uint8_t pflags;
    uint8_t reads;
};

} // namespace vu1x
