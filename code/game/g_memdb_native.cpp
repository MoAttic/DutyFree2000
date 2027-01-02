// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_memdb_native.h"
#include "g_mem_native.h"
#include <utility>

namespace {
/** Record offsets, sizes and limits of mem/memdb.c. */
constexpr int kMemdbLargeBytes = 0x200000;
constexpr int kMemdbMediumBytes = 0x40000;
constexpr int kMemdbStaticBytes = 10240;

/** The bytes of one draw list buffer that a level asks for by its mode, or zero for the small ones
 *  that the program holds. */
uint32_t level_buffer_bytes(uint32_t mode) {
    if (mode == 2) {
        return kMemdbLargeBytes;
    }
    return mode == 1 ? kMemdbMediumBytes : 0;
}
} // namespace

/** Takes the memory of the two buffers of a level and starts them. */
void MemdbUnit::memdbReset() {
    const uint32_t size = level_buffer_bytes(arg(0));
    if (size) {
        slot(globals.buflen) = size;
        slot(globals.memdbbuffer) = take_memory(*this, 2 * size, Arenas::Level);
    }
    memdbRestart();
}

/** Sizes and resets the memory debug buffers. */
void MemdbUnit::memdbRestart() {
    auto &s = globals;
    const uint32_t dynamic = level_buffer_bytes(arg(0));
    uint32_t size = dynamic ? dynamic : kMemdbStaticBytes;
    auto base = dynamic ? word(s.memdbbuffer) : s.dbuf;
    slot(s.buflen) = size;
    slot(s.curbuf) = slot(s.curbufat) = base;
    slot(s.lastbuf) = base + size;
}

/** Swaps the memory debug buffers for the next frame. */
void MemdbUnit::memdbTick() {
    auto &s = globals;
    slot(s.printfree) = 0;
    std::swap(slot(s.curbuf), slot(s.lastbuf));
    slot(s.curbufat) = word(s.curbuf);
}

/** Marks the memory debug buffer as free to print. */
void MemdbUnit::memdbPrintFree() {
    slot(globals.printfree) = 1;
}

/** Takes memory of the draw list that is being built. */
uint32_t take_draw_memory(GuestCall &call, uint32_t bytes) {
    uint32_t &at = call.slot(call.globals.curbufat);
    const uint32_t taken = at;
    at += bytes;
    call.slot(call.globals.dballoc) += bytes;
    return taken;
}

/** Hands out space from the memory debug buffer. */
void MemdbUnit::memdbAlloc() {
    result(take_draw_memory(*this, arg(0)));
}
