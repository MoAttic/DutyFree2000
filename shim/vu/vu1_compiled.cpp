// SPDX-License-Identifier: GPL-3.0-or-later
#include "vu/vu1_compiled.h"
#include <cstring>

uint64_t vu1_micro_hash(std::span<const uint8_t> bytes) {
    uint64_t hash = 1469598103934665603ull;
    for (uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

const VU1CompiledProgram *vu1_lookup_compiled(const VU1 &v, uint32_t pc) {
    pc &= 0x7FF;
    for (const auto &program : vu1_compiled_programs) {
        if (pc - program.entry >= program.words.size())
            continue;
        auto micro = std::span(v.micro).subspan(program.entry * 8, program.words.size_bytes());
        if (vu1_micro_hash(micro) == program.hash &&
            std::memcmp(micro.data(), program.words.data(), micro.size()) == 0)
            return &program;
    }
    return nullptr;
}
