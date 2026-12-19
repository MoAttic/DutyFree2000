// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 interpreter: the state, and the entry points the VIF1 and the tests use.
#pragma once
#include <cstdint>
#include <cstdio>

struct VU1 {
    alignas(16) uint32_t vf[32][4];
    uint16_t vi[16];
    alignas(16) uint32_t acc[4];
    float q, p, i_reg;
    uint32_t r;
    uint32_t status, mac, clip;
    uint32_t tpc;
    uint8_t micro[16384];
    alignas(16) uint8_t data[16384];
    uint64_t instructions;
    uint64_t kicks;
    int top, itop;
    bool hit_limit;
};

VU1 *vu1_get();
void vu1_micro_touched();
void vu1_run(uint32_t start_pc);
void vu1_reset(VU1 *v);
// Run from the instruction index pc until the E bit and its delay slot, or until max_pairs pairs
// ran.
void vu1_execute(VU1 *v, uint32_t pc, uint64_t max_pairs);
// Use a matching static program if available. Return whether compiled pairs ran.
bool vu1_execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs);
void vu1_report(FILE *f);

// What the interpreter needs from the machine around it.
void vif1_set_tpc(uint32_t tpc);
void vu1_xgkick(const uint8_t *data, uint32_t qword_addr); // implemented by the shim, or by a test
uint32_t vif1_top();
uint32_t vif1_itop();
