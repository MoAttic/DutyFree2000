// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "vu/vu1.h"
#include <span>

struct VU1PairContext;

/** One compiled VU1 program: where it starts, its hash, its words and its step function. */
struct VU1CompiledProgram {
    uint32_t entry;
    uint64_t hash;
    std::span<const uint64_t> words;
    void (*step)(VU1PairContext &, uint32_t);
};

extern const std::span<const VU1CompiledProgram> vu1_compiled_programs;
/** Hash a span of micro memory bytes with FNV 1a. */
uint64_t vu1_micro_hash(std::span<const uint8_t> bytes);
/** Find the compiled program that matches the micro memory at pc, or return nullptr. */
const VU1CompiledProgram *vu1_lookup_compiled(const VU1 &v, uint32_t pc);
