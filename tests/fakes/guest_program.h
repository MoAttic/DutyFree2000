// SPDX-License-Identifier: GPL-3.0-or-later
// A small guest of real MIPS code for the tests that need a running guest and have no disc. A main
// thread mixes the pads into memory, a worker waits on a semaphore, and a vertical blank handler
// signals it.
#pragma once
#include "client/in_public.h"
#include "g_joy_input.h"
#include "g_r5900_interp.h"
#include "shim.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

extern PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[];

namespace dfs::test {
using U = uint32_t;
constexpr U kBase = 0x200000, kWorker = kBase + 0x200, kHandler = kBase + 0x300;
constexpr U kCodeBytes = 0x400;
constexpr U kSemaBlock = 0x800, kThreadBlock = 0x840;
constexpr U kMixed = 0x900, kWakes = 0x904, kSeen = 0x908;
constexpr U kPadBuffer = 0x4000, kPadHalf = 0x80, kSecondPad = kPadBuffer + 0x100;

enum Reg : U {
    zero = 0,
    v0 = 2,
    v1 = 3,
    a0 = 4,
    a1 = 5,
    a2 = 6,
    a3 = 7,
    t0 = 8,
    t1 = 9,
    t2 = 10,
    s0 = 16,
    ra = 31
};
enum Call : U {
    kCreateSema = 1,
    kCreateThread,
    kStartThread,
    kAddHandler,
    kEnable,
    kWait,
    kSignal
};

constexpr U immediate(U op, U s, U t, U value) {
    return op << 26 | s << 21 | t << 16 | (value & 0xFFFF);
}
constexpr U special(U s, U t, U d, U shift, U fn) {
    return s << 21 | t << 16 | d << 11 | shift << 6 | fn;
}
constexpr U li(U t, U value) {
    return immediate(9, zero, t, value);
}
constexpr U lw(U t, U address) {
    return immediate(35, zero, t, address);
}
constexpr U sw(U t, U address) {
    return immediate(43, zero, t, address);
}
constexpr U addu(U d, U s, U t) {
    return special(s, t, d, 0, 33);
}
constexpr U exclusive_or(U d, U s, U t) {
    return special(s, t, d, 0, 38);
}
constexpr U shift_left(U d, U t, U by) {
    return special(0, t, d, by, 0);
}
constexpr U kSyscall = special(0, 0, 0, 0, 12), kReturn = special(ra, 0, 0, 0, 8), kNop = 0;

/** Writes a list of instructions and closes a loop over its tail. */
inline void assemble(uint8_t *ram, U at, std::vector<U> code, size_t loop_from) {
    if (loop_from < code.size()) {
        const auto back = static_cast<int>(loop_from) - static_cast<int>(code.size()) - 1;
        code.push_back(immediate(4, zero, zero, static_cast<U>(back)));
        code.push_back(kNop);
    }
    std::memcpy(ram + at, code.data(), code.size() * sizeof(U));
}

inline void put(uint8_t *ram, U at, U value) {
    std::memcpy(ram + at, &value, sizeof value);
}
inline U get(U at) {
    U value;
    std::memcpy(&value, g_ram + at, sizeof value);
    return value;
}

/** Lays the program into memory. The main thread spins through its field like a game that measures
 *  time. One that rests waits for the vertical blank instead, so a field costs next to nothing. */
inline void load_program(uint8_t *ram, bool rests = false) {
    put(ram, kSemaBlock + 4, 100);
    put(ram, kThreadBlock + 4, kWorker);
    put(ram, kThreadBlock + 8, 0x10000);
    put(ram, kThreadBlock + 12, 0x4000);
    std::vector<U> main = {li(v1, kCreateSema),
                           li(a0, kSemaBlock),
                           kSyscall,
                           li(v1, kCreateThread),
                           li(a0, kThreadBlock),
                           kSyscall,
                           li(v1, kStartThread),
                           li(a0, 2),
                           li(a1, 0),
                           kSyscall,
                           li(v1, kAddHandler),
                           li(a0, 2),
                           immediate(15, 0, a1, kHandler >> 16),
                           immediate(13, a1, a1, kHandler & 0xFFFF),
                           li(a2, 0),
                           li(a3, 0),
                           kSyscall,
                           li(v1, kEnable),
                           li(a0, 2),
                           kSyscall};
    const size_t loop = main.size();
    main.insert(main.end(), {lw(t0, kPadBuffer), lw(t1, kPadBuffer + kPadHalf), addu(s0, s0, t0),
                             exclusive_or(s0, s0, t1), shift_left(t2, s0, 5), addu(s0, s0, t2),
                             lw(t0, kSecondPad), addu(s0, s0, t0), lw(t1, kSecondPad + kPadHalf),
                             exclusive_or(s0, s0, t1), sw(s0, kMixed)});
    if (rests) {
        main.insert(main.end(), {li(v1, kWait), li(a0, 1), kSyscall});
    }
    assemble(ram, kBase, main, loop);
    assemble(ram, kWorker,
             {li(v1, kWait), li(a0, 1), kSyscall, lw(t0, kWakes), immediate(9, t0, t0, 1),
              sw(t0, kWakes), lw(t1, kMixed), sw(t1, kSeen)},
             0);
    std::vector<U> handler = {li(v1, kSignal), li(a0, 1), kSyscall};
    if (rests) {
        handler.insert(handler.end(), {li(v1, kSignal), li(a0, 1), kSyscall}); // both threads wait
    }
    handler.insert(handler.end(), {kReturn, kNop});
    const size_t none = handler.size();
    assemble(ram, kHandler, handler, none);
    std::fill_n(g_ps2RecompiledFunctionTable, kCodeBytes / sizeof(U), r5900_interpret);
    const char *names[] = {"CreateSema", "CreateThread", "StartThread", "AddIntcHandler",
                           "EnableIntc", "WaitSema",     "iSignalSema"};
    int number = kCreateSema;
    for (const char *name : names) {
        shim_syscall(number++, name);
    }
}

/** The guest buffer that shows the pad of each player, zero for a player without one. */
inline std::array<U, kGuestPlayers> g_pad_buffers{};

/** Writes the pads of a field into guest memory, one half of a buffer after the other. */
inline void show_pads() {
    for (unsigned player = 0; player < kGuestPlayers; ++player) {
        if (g_pad_buffers[player] == 0) {
            continue;
        }
        const GamePad &pad = g_pad_seats[player].pad;
        const U half = static_cast<U>(k_vblank_count() % 2) * kPadHalf;
        put(g_ram, g_pad_buffers[player] + half,
            U{pad.buttons} | U{pad.axes[2]} << 16 | U{pad.connected} << 24);
    }
}

/** Shows the pad of a player in a guest buffer from the next field on. */
inline void open_pad(unsigned player, U buffer) {
    g_pad_buffers[player] = buffer;
    k_tick_hook = show_pads;
}

} // namespace dfs::test
