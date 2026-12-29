// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

// The guest interface used by the kernel and IOP servers.
extern uint8_t *g_ram;
extern void (*k_tick_hook)();
uint64_t k_vblank_count();
/** Stops the run with exit 78 and a boot-missing line naming the call the shim does not serve. */
[[noreturn]] void shim_missing(const std::string &what);
/** Runs a guest function to its return with up to four arguments in a0 to a3. Interrupts and other
 *  threads wait until it returns, so the function MUST NOT wait for them. */
void k_call_guest(uint32_t addr, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0);

/** Mask that turns a cached, uncached or physical EE address into an offset of main memory. */
inline constexpr uint32_t kGuestPhysMask = 0x1FFFFFFFu;

/** Returns the host pointer of the main memory byte that a guest address names. */
inline uint8_t *ram_ptr(uint32_t address) {
    return g_ram + (address & kGuestPhysMask);
}

namespace guest {
/** Reads one little endian word of guest memory. */
inline uint32_t rd32(uint32_t address) {
    uint32_t value;
    std::memcpy(&value, ram_ptr(address), sizeof value);
    return value;
}

/** Writes one little endian word of guest memory. */
inline void wr32(uint32_t address, uint32_t value) {
    std::memcpy(ram_ptr(address), &value, sizeof value);
}

/** Calls the end function of an RPC with its argument when the caller gave one. */
inline void complete_rpc(uint32_t callback, uint32_t argument) {
    if (callback) {
        k_call_guest(callback, argument);
    }
}
} // namespace guest
