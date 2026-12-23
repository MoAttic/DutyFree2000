// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 interpreter: the state, and the entry points the VIF1 and the tests use.
#pragma once
#include <cstdint>
#include <cstdio>

/** The sizes of the VU1 register files and memories, in elements and bytes. */
inline constexpr unsigned kVu1FloatRegs = 32;
inline constexpr unsigned kVu1IntRegs = 16;
inline constexpr unsigned kVu1Lanes = 4;
inline constexpr unsigned kVu1MemBytes = 16384;
inline constexpr unsigned kVu1Align = 16;

/** The whole state of the VU1: registers, flags, micro memory and data memory. */
struct VU1 {
    alignas(kVu1Align) uint32_t vf[kVu1FloatRegs][kVu1Lanes];
    uint16_t vi[kVu1IntRegs];
    alignas(kVu1Align) uint32_t acc[kVu1Lanes];
    float q, p, i_reg;
    uint32_t r;
    uint32_t status, mac, clip;
    uint32_t tpc;
    uint8_t micro[kVu1MemBytes];
    alignas(kVu1Align) uint8_t data[kVu1MemBytes];
    uint64_t instructions;
    uint64_t kicks;
    int top, itop;
    bool hit_limit;
};

/** Return the one VU1 the shim runs. */
VU1 *vu1_get();
/** Tell the interpreter that micro memory changed, so decoded pairs are made again. */
void vu1_micro_touched();
/** Run the micro program from start_pc on the shim VU1, as a VIF1 microprogram call does. */
void vu1_run(uint32_t start_pc);
/** Clear a VU1 to its power on state. */
void vu1_reset(VU1 *v);
/**
 * Run from the instruction index pc until the E bit and its delay slot, or until max_pairs pairs
 * ran.
 */
void vu1_execute(VU1 *v, uint32_t pc, uint64_t max_pairs);
/** Use a matching static program if available. Return whether compiled pairs ran. */
bool vu1_execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs);
/** Print the pair and kick counts and the programs run to f. */
void vu1_report(FILE *f);

/** Set the program counter the VIF1 continues from after a microprogram ended. */
void vif1_set_tpc(uint32_t tpc);
/** Send the GIF packet at a quad word address of VU1 data memory, as XGKICK does. */
void vu1_xgkick(const uint8_t *data, uint32_t qword_addr);
/** Return the VIF1 TOP register. */
uint32_t vif1_top();
/** Return the VIF1 ITOP register. */
uint32_t vif1_itop();
