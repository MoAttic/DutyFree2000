// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

// The guest interface used by the kernel and IOP servers.
extern uint8_t *g_ram;
extern void (*k_vblank_hook)();
uint64_t k_vblank_count();
[[noreturn]] void shim_missing(const std::string &what);
void k_call_guest(uint32_t addr, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0);

inline uint8_t *ram_ptr(uint32_t address) {
    return g_ram + (address & 0x1FFFFFFFu);
}

namespace guest {
inline uint32_t rd32(uint32_t address) {
    uint32_t value;
    std::memcpy(&value, ram_ptr(address), sizeof value);
    return value;
}

inline void wr32(uint32_t address, uint32_t value) {
    std::memcpy(ram_ptr(address), &value, sizeof value);
}

inline void complete_rpc(uint32_t callback, uint32_t argument) {
    if (callback)
        k_call_guest(callback, argument);
}
} // namespace guest
