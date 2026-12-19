// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "vu/vu1.h"
#include <span>

struct VU1PairContext;

struct VU1CompiledProgram {
    uint32_t entry;
    uint64_t hash;
    std::span<const uint64_t> words;
    void (*step)(VU1PairContext &, uint32_t);
};

extern const std::span<const VU1CompiledProgram> vu1_compiled_programs;
uint64_t vu1_micro_hash(std::span<const uint8_t> bytes);
const VU1CompiledProgram *vu1_lookup_compiled(const VU1 &v, uint32_t pc);
