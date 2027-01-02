// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_mem_native.h"
extern "C" {
#include "g_system.h"
}

namespace {
/** Record offsets, sizes and limits of mem/mem.c. */
constexpr int kAlign64Mask = 63;
constexpr uint32_t kEightByteMask = 7u;
constexpr int kEightByteRoundUp = 7;
constexpr int kEternalArenaBytes = 0x72b000;
constexpr int kLocalHeaderBaseIndex = 3;
constexpr int kLocalHeaderBytes = 16;
constexpr int kLocalHeaderWordCount = 4;
constexpr int kLocalMagicFirst = 0x41434f4c;
constexpr int kLocalMagicSecond = 0x4d454d4c;
constexpr int kMarkStrideBytes = 8;

/** The call of the kernel that ends the program. */
constexpr int kExitCall = 4;

/** Returns the game memory arenas of the guest. */
GameMemory &arenas(GuestCall &c) {
    return *c.memory<GameMemory>(c.globals.mem_eternal_at);
}

/** Fills a guest range with the debug mark pattern and yields to the scheduler between blocks. */
void mark(GuestCall &c, uint32_t from, uint32_t to) {
    if (from < to) {
        auto bytes = (to - from + kEightByteRoundUp) & ~kEightByteMask;
        auto p = c.memory<uint8_t>(from, bytes);
        // Each taken back edge advances the EE scheduler.
        for (uint32_t i = 0; i < bytes; i += kMarkStrideBytes) {
            dfs_mark(p + i, c.globals.earlyUS != 0);
            if (i + kMarkStrideBytes < bytes && c.runtime->eeCheckpointDue()) {
                return;
            }
        }
    }
}

/** Ends the program, as the game does when its memory is full or damaged. */
void end_program(const GuestCall &c) {
    c.runtime->host.kernel_trap(kExitCall, c.ctx);
}

/** Moves the level or the eternal arena on to a multiple of sixty four bytes. */
void align_arena(GuestCall &c, Arenas kind) {
    auto &m = arenas(c);
    auto &a = kind == Arenas::Eternal ? m.eternal : m.level;
    const uint32_t delta = (-a.at) & kAlign64Mask;
    a.at += delta;
    a.free -= delta;
}

/** Allocates the block that a call of the game asks for, or gives zero for an unknown arena. */
void allocate(GuestCall &c, bool align) {
    const uint32_t type = c.arg(1);
    if (type > static_cast<uint32_t>(Arenas::Eternal)) {
        return c.result(0);
    }
    const auto kind = static_cast<Arenas>(type);
    if (align && kind != Arenas::Local) {
        align_arena(c, kind);
    }
    c.result(take_memory(c, c.arg(0), kind));
}
} // namespace

uint32_t take_memory(GuestCall &c, uint32_t bytes, Arenas kind) {
    auto &m = arenas(c);
    auto &a = kind == Arenas::Eternal ? m.eternal : m.level;
    const bool local = kind == Arenas::Local;
    const uint32_t total = bytes + (local ? kLocalHeaderBytes : 0);
    if (int32_t(a.free) < int32_t(total)) {
        end_program(c);
        return 0;
    }
    uint32_t p = a.at;
    if (!local) {
        a.at += bytes;
    } else {
        auto base = m.local - total;
        auto h = c.memory<uint32_t>(base, kLocalHeaderWordCount);
        h[0] = kLocalMagicFirst;
        h[1] = kLocalMagicSecond;
        h[2] = bytes;
        h[kLocalHeaderBaseIndex] = base;
        m.local = base;
        p = base + kLocalHeaderBytes;
    }
    a.free -= total;
    return p;
}

/** Returns the bytes left in the level arena. */
void MemUnit::memGetFreeLevel() {
    auto &a = arenas(*this).level;
    result(a.end - a.at);
}

/** Returns the bytes left in the eternal arena. */
void MemUnit::memGetFreeEter() {
    auto &a = arenas(*this).eternal;
    result(a.end - a.at);
}

/** Marks a guest memory range with the debug pattern. */
void MemUnit::memMark() {
    mark(*this, arg(0), arg(1));
}

/** Checks a guest block for the debug pattern. */
void MemUnit::memCheck() {
    result(dfs_check(memory<uint8_t>(arg(0), kMarkStrideBytes), globals.earlyUS != 0));
}

/** Releases the whole local arena back to the level arena. */
void MemUnit::memLocalFree() {
    auto &m = arenas(*this);
    m.level.free += m.level.end - m.local;
    m.local = m.level.end;
}

/** Clears the level arena unless the level restarts. */
void MemUnit::memEnd() {
    if (!word(globals.restart)) {
        auto &m = arenas(*this);
        m.level = {};
        m.local = 0;
    }
}

/** Lays out the eternal and level arenas inside the guest buffer. */
void MemUnit::memMake() {
    slot(globals.memBuffer) = arg(0);
    slot(globals.memBuffer + kWordBytes) = arg(1);
    auto &m = arenas(*this);
    m.eternal = {arg(0), arg(0) + kEternalArenaBytes, kEternalArenaBytes};
    m.level = {m.eternal.end, arg(0) + arg(1), arg(1) - kEternalArenaBytes};
    m.local = m.level.end;
    mark(*this, m.eternal.at, m.eternal.end);
    mark(*this, m.level.at, m.level.end);
}

/** Resets the level arena to the full buffer past the eternal arena. */
void MemUnit::memReset() {
    auto &m = arenas(*this);
    auto base = word(globals.memBuffer), size = word(globals.memBuffer + kWordBytes);
    m.level = {base + kEternalArenaBytes, base + size, size - kEternalArenaBytes};
    m.local = m.level.end;
    mark(*this, m.level.at, m.level.end);
}

/** Allocates guest memory without extra alignment. */
void MemUnit::memAlloc() {
    allocate(*this, false);
}

/** Allocates guest memory aligned to sixty four bytes. */
void MemUnit::memAllocAlign64() {
    allocate(*this, true);
}

/** Frees the newest local allocation after checking its header. */
void MemUnit::memFree() {
    auto h = memory<uint32_t>(arg(0) - kLocalHeaderBytes, kLocalHeaderWordCount);
    auto &m = arenas(*this);
    if (h[0] != kLocalMagicFirst || h[1] != kLocalMagicSecond ||
        h[kLocalHeaderBaseIndex] != m.local) {
        end_program(*this);
        return;
    }
    auto size = h[2] + kLocalHeaderBytes;
    m.local += size;
    m.level.free += size;
    mark(*this, arg(0) - kLocalHeaderBytes, arg(0) - kLocalHeaderBytes + size);
}
