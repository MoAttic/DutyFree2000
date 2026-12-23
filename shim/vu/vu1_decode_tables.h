// SPDX-License-Identifier: GPL-3.0-or-later
// The decode tables of the VU1 pre-decoder: the upper half rows by op and form, and the lower
// half seeds by opcode and by op11. The decode functions look every instruction up here.
#pragma once
#include "vu/vu1_decode_types.h"

namespace vu1x {

inline constexpr uint8_t kBcOps[7] = {U_ADD_BC, U_SUB_BC, U_MADD_BC, U_MSUB_BC,
                                      U_MAX_BC, U_MIN_BC, U_MUL_BC};

inline constexpr uint32_t kFirstMidOp = 0x1Cu;
inline constexpr uint32_t kFirstSpecialOp = 0x3Cu;
inline constexpr uint32_t kBcOpLimit = 0x1Cu;
inline constexpr uint32_t kMidOpCount = 20u;
inline constexpr uint32_t kSpecialForms = 12u;

/** The ops 0x1C to 0x2F: the Q and I forms and the plain three register forms. */
inline constexpr UpperEntry kUpperMid[kMidOpCount] = {
    {U_MUL_Q, 0, W_FD},  {U_MAX_I, 0, W_FD},   {U_MUL_I, 0, W_FD},  {U_MIN_I, 0, W_FD},
    {U_ADD_Q, 0, W_FD},  {U_MADD_Q, 0, W_FD},  {U_ADD_I, 0, W_FD},  {U_MADD_I, 0, W_FD},
    {U_SUB_Q, 0, W_FD},  {U_MSUB_Q, 0, W_FD},  {U_SUB_I, 0, W_FD},  {U_MSUB_I, 0, W_FD},
    {U_ADD_FT, 0, W_FD}, {U_MADD_FT, 0, W_FD}, {U_MUL_FT, 0, W_FD}, {U_MAX_FT, 0, W_FD},
    {U_SUB_FT, 0, W_FD}, {U_MSUB_FT, 0, W_FD}, {U_OPMSUB, 0, W_FD}, {U_MIN_FT, 0, W_FD},
};

/** The special groups, by form (bits 6 to 10) and group (the low two bits of the op). */
inline constexpr UpperEntry kUpperSpecial[kSpecialForms][4] = {
    {{U_ADD_BC, PF_U_ACC, W_NONE},
     {U_ADD_BC, PF_U_ACC, W_NONE},
     {U_ADD_BC, PF_U_ACC, W_NONE},
     {U_ADD_BC, PF_U_ACC, W_NONE}},
    {{U_SUB_BC, PF_U_ACC, W_NONE},
     {U_SUB_BC, PF_U_ACC, W_NONE},
     {U_SUB_BC, PF_U_ACC, W_NONE},
     {U_SUB_BC, PF_U_ACC, W_NONE}},
    {{U_MADD_BC, PF_U_ACC, W_NONE},
     {U_MADD_BC, PF_U_ACC, W_NONE},
     {U_MADD_BC, PF_U_ACC, W_NONE},
     {U_MADD_BC, PF_U_ACC, W_NONE}},
    {{U_MSUB_BC, PF_U_ACC, W_NONE},
     {U_MSUB_BC, PF_U_ACC, W_NONE},
     {U_MSUB_BC, PF_U_ACC, W_NONE},
     {U_MSUB_BC, PF_U_ACC, W_NONE}},
    {{U_ITOF, 0, W_FT}, {U_ITOF, 0, W_FT}, {U_ITOF, 0, W_FT}, {U_ITOF, 0, W_FT}},
    {{U_FTOI, 0, W_FT}, {U_FTOI, 0, W_FT}, {U_FTOI, 0, W_FT}, {U_FTOI, 0, W_FT}},
    {{U_MUL_BC, PF_U_ACC, W_NONE},
     {U_MUL_BC, PF_U_ACC, W_NONE},
     {U_MUL_BC, PF_U_ACC, W_NONE},
     {U_MUL_BC, PF_U_ACC, W_NONE}},
    {{U_MUL_Q, PF_U_ACC, W_NONE},
     {U_ABS, 0, W_FT},
     {U_MUL_I, PF_U_ACC, W_NONE},
     {U_CLIP, 0, W_NONE}},
    {{U_ADD_Q, PF_U_ACC, W_NONE},
     {U_MADD_Q, PF_U_ACC, W_NONE},
     {U_ADD_I, PF_U_ACC, W_NONE},
     {U_MADD_I, PF_U_ACC, W_NONE}},
    {{U_SUB_Q, PF_U_ACC, W_NONE},
     {U_MSUB_Q, PF_U_ACC, W_NONE},
     {U_SUB_I, PF_U_ACC, W_NONE},
     {U_MSUB_I, PF_U_ACC, W_NONE}},
    {{U_ADD_FT, PF_U_ACC, W_NONE},
     {U_MADD_FT, PF_U_ACC, W_NONE},
     {U_MUL_FT, PF_U_ACC, W_NONE},
     {U_NOP, 0, W_NONE}},
    {{U_SUB_FT, PF_U_ACC, W_NONE},
     {U_MSUB_FT, PF_U_ACC, W_NONE},
     {U_OPMULA, 0, W_NONE},
     {U_NOP, 0, W_NONE}},
};

/** The lower ops that need no sub decode, by the opcode in the top seven bits. */
inline constexpr LowerSeed kLowerSeeds[] = {
    {0x00, L_LQ, 0, R_NONE},
    {0x01, L_SQ, 0, R_FS},
    {0x04, L_ILW, 0, R_NONE},
    {0x05, L_ISW, 0, R_NONE},
    {0x08, L_IADDIU, 0, R_NONE},
    {0x09, L_ISUBIU, 0, R_NONE},
    {0x10, L_FCEQ, PF_SNAP_FLAGS, R_NONE},
    {0x11, L_FCSET, 0, R_NONE},
    {0x12, L_FCAND, PF_SNAP_FLAGS, R_NONE},
    {0x13, L_FCOR, PF_SNAP_FLAGS, R_NONE},
    {0x14, L_FSEQ, PF_SNAP_FLAGS, R_NONE},
    {0x15, L_FSSET, 0, R_NONE},
    {0x16, L_FSAND, PF_SNAP_FLAGS, R_NONE},
    {0x17, L_FSOR, PF_SNAP_FLAGS, R_NONE},
    {0x18, L_FMEQ, PF_SNAP_FLAGS, R_NONE},
    {0x1A, L_FMAND, PF_SNAP_FLAGS, R_NONE},
    {0x1B, L_FMOR, PF_SNAP_FLAGS, R_NONE},
    {0x1C, L_FCGET, PF_SNAP_FLAGS, R_NONE},
    {0x20, L_B, PF_BRANCH, R_NONE},
    {0x21, L_BAL, PF_BRANCH, R_NONE},
    {0x24, L_JR, PF_BRANCH, R_NONE},
    {0x25, L_JALR, PF_BRANCH, R_NONE},
    {0x28, L_IBEQ, PF_BRANCH, R_NONE},
    {0x29, L_IBNE, PF_BRANCH, R_NONE},
    {0x2C, L_IBLTZ, PF_BRANCH, R_NONE},
    {0x2D, L_IBGTZ, PF_BRANCH, R_NONE},
    {0x2E, L_IBLEZ, PF_BRANCH, R_NONE},
    {0x2F, L_IBGEZ, PF_BRANCH, R_NONE},
};

/** The integer ops of the special opcode, by the low six bits of op11. */
inline constexpr LowerSeed kLowSixSeeds[] = {
    {0x30, L_IADD, 0, R_NONE}, {0x31, L_ISUB, 0, R_NONE}, {0x32, L_IADDI, 0, R_NONE},
    {0x34, L_IAND, 0, R_NONE}, {0x35, L_IOR, 0, R_NONE},
};

/** The remaining special ops, by the whole op11. An op11 not listed is an EFU op. */
inline constexpr LowerSeed kSpecialSeeds[] = {
    {0x33C, L_MOVE, 0, R_FS},     {0x33D, L_MR32, 0, R_FS},   {0x37C, L_LQI, 0, R_NONE},
    {0x37D, L_SQI, 0, R_FS},      {0x37E, L_LQD, 0, R_NONE},  {0x37F, L_SQD, 0, R_FS},
    {0x3BC, L_DIV, 0, R_BOTH},    {0x3BD, L_SQRT, 0, R_FT},   {0x3BE, L_RSQRT, 0, R_BOTH},
    {0x3BF, L_NOP, 0, R_NONE},    {0x3FC, L_MTIR, 0, R_FS},   {0x3FD, L_MFIR, 0, R_NONE},
    {0x3FE, L_ILWR, 0, R_NONE},   {0x3FF, L_ISWR, 0, R_NONE}, {0x43C, L_RNEXT, 0, R_NONE},
    {0x43D, L_RGET, 0, R_NONE},   {0x43E, L_RINIT, 0, R_FS},  {0x43F, L_RXOR, 0, R_FS},
    {0x67C, L_MFP, 0, R_NONE},    {0x6BC, L_XTOP, 0, R_NONE}, {0x6BD, L_XITOP, 0, R_NONE},
    {0x6FC, L_XGKICK, 0, R_NONE}, {0x7BF, L_NOP, 0, R_NONE},
};

} // namespace vu1x
