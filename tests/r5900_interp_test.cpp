// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "ee/guest.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/guest_program.h"
#include "g_r5900_interp.h"
#include "gs/gs_state.h"
#include "iop/pad.h"
#include "shim.h"
#include <algorithm>
#include <bit>
#include <cassert>
#include <stdexcept>
#include <string_view>
#include <vector>

using U = uint32_t;
constexpr U base = 0x200000;
constexpr U i(U op, U s, U t, U imm) {
    return op << 26 | s << 21 | t << 16 | (imm & 65535);
}
constexpr U r(U op, U s, U t, U d, U h, U fn) {
    return i(op, s, t, d << 11 | h << 6 | fn);
}
constexpr U ret = r(0, 31, 0, 0, 0, 8);
constexpr U callee = base + 0x400;
constexpr U descriptor = 0x800;
static void nested(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    ctx->pc = callee;
    rt->dispatchGuestBranch(ram, ctx,
                            {callee, 0, 0, PS2Runtime::GuestBranchKind::DirectCall, "nested"});
}
/** A guest function that the host calls ends before a due interrupt or a better thread runs. Both
 *  would use the stack that it stands on. */
static void test_host_call(uint8_t *ram, R5900Context &main) {
    constexpr U host_fn = base + 0x460;
    constexpr U seen = descriptor + 2;
    constexpr int thread_mark = 7;
    static U thread;
    main.r[4] = _mm_cvtsi32_si128(descriptor);
    assert(k_syscall("CreateThread", &main));
    thread = getRegU32(&main, 2);
    g_ps2RecompiledFunctionTable[(host_fn - base) / 4] = [](uint8_t *bytes, R5900Context *,
                                                            PS2Runtime *) {
        R5900Context c;
        c.r[4] = _mm_cvtsi32_si128(int(thread));
        c.r[5] = _mm_cvtsi32_si128(thread_mark);
        assert(k_syscall("StartThread", &c));
        k_dmac_raise(1);
        k_checkpoint();
        bytes[seen] = bytes[descriptor];
    };
    ram[descriptor] = 0;
    ram[seen] = 1;
    k_call_guest(host_fn, 0);
    assert(ram[seen] == 0 && ram[descriptor] == 0);
    k_checkpoint();
    assert(ram[descriptor] == thread_mark);
    main.r[4] = _mm_cvtsi32_si128(int(thread));
    assert(k_syscall("DeleteThread", &main));
}
static void test_guest_threads(uint8_t *ram, PS2Runtime &rt) {
    R5900Context main;
    g_ram = ram;
    g_rt = &rt;
    // The clock counts guest work. On the clock of the wall a slow machine reaches the end of a
    // field, which goes to a raster queue that this test never starts.
    dfs::sys::fake_diagnostics().realtime = false;
    k_init();
    // A higher priority guest returns to its caller and can reuse its thread slot.
    U fields[] = {0, callee, 0x10000, 0x4000, 0, 0, 0, 0};
    std::memcpy(ram + descriptor, fields, sizeof fields);
    g_ps2RecompiledFunctionTable[(callee - base) / 4] = [](uint8_t *bytes, R5900Context *ctx,
                                                           PS2Runtime *) {
        bytes[descriptor] = uint8_t(getRegU32(ctx, 4));
    };
    main.r[4] = _mm_cvtsi32_si128(descriptor);
    assert(k_syscall("CreateThread", &main));
    main.r[4] = main.r[2];
    for (int value : {7, 19}) {
        main.r[5] = _mm_cvtsi32_si128(value);
        assert(k_syscall("StartThread", &main));
        assert(ram[descriptor] == value);
    }
    assert(k_syscall("DeleteThread", &main));
    // A completed DMAC interrupt runs before an overdue alarm so gsMain can release its timeout.
    constexpr U dmac_fn = base + 0x420;
    constexpr U alarm_fn = base + 0x440;
    ram[descriptor] = 0;
    ram[descriptor + 1] = 0;
    g_ps2RecompiledFunctionTable[(dmac_fn - base) / 4] =
        [](uint8_t *bytes, R5900Context *, PS2Runtime *) { bytes[descriptor] = 1; };
    g_ps2RecompiledFunctionTable[(alarm_fn - base) / 4] =
        [](uint8_t *bytes, R5900Context *, PS2Runtime *) { bytes[descriptor + 1] = 1; };
    main.r[4] = _mm_cvtsi32_si128(1);
    main.r[5] = _mm_cvtsi32_si128(dmac_fn);
    main.r[6] = _mm_cvtsi32_si128(0);
    main.r[7] = _mm_cvtsi32_si128(0);
    assert(k_syscall("AddDmacHandler", &main));
    main.r[4] = _mm_cvtsi32_si128(1);
    assert(k_syscall("EnableDmac", &main));
    main.r[4] = _mm_cvtsi32_si128(0); // 0 ticks -> already due on next deliver()
    main.r[5] = _mm_cvtsi32_si128(alarm_fn);
    main.r[6] = _mm_cvtsi32_si128(0);
    assert(k_syscall("SetAlarm", &main));
    const U alarm_id = getRegU32(&main, 2);
    k_dmac_raise(1);
    k_checkpoint();
    assert(ram[descriptor] == 1 && ram[descriptor + 1] == 0);
    main.r[4] = _mm_cvtsi32_si128(alarm_id);
    assert(k_syscall("ReleaseAlarm", &main));
    test_host_call(ram, main);
    k_shutdown();
    g_ram = nullptr;
    g_rt = nullptr;
}

/** Ends the program, which never returns by itself. */
struct Finished {};

/** A program built from generated sources names no interpreter core, so no moment of it is flat.
 *  When both its threads wait for the vertical blank, the field still starts and wakes them, as it
 *  does in the standalone build, and the run reports no deadlock. */
static void test_field_without_core(uint8_t *ram) {
    auto &diag = dfs::sys::fake_diagnostics();
    diag.realtime = false;
    diag.headless = true;
    diag.native_promote = false;
    dfs::test::load_program(ram, true);
    k_set_core({});
    shim_set_limit(UINT64_MAX);
    k_init();
    gs_init();
    pad_init("");
    auto game = GetGameAPI(shim_imports());
    assert(game);
    try {
        (void)game->boot(ram, dfs::test::kBase, [] {
            for (int field = 0; field < 3; ++field) {
                k_run_field();
            }
            assert(dfs::test::get(dfs::test::kWakes) > 0);
            throw Finished{};
        });
        assert(false && "the program returned");
    } catch (const Finished &) {
    }
    k_shutdown();
}

/** A jump out of the program ends the process with exit 78, naming the jump and its address. */
static void test_jump_outside(uint8_t *ram) {
    PS2Runtime rt(shim_imports());
    rt.rdram = ram;
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount,
                r5900_interpret);
    constexpr U program[] = {r(0, 10, 0, 0, 0, 8), 0};
    std::memcpy(ram + base, program, sizeof program);
    R5900Context c;
    c.pc = base;
    c.r[10] = _mm_cvtsi32_si128(0x100000);
    r5900_interpret(ram, &c, &rt);
    assert(false && "the jump ran on");
}

constexpr U kOuterStack = 0x20000, kInterruptMark = 0x900;
/** How far below the outer stack the interrupt handler of this test would keep its return address
 * if the kernel took that stack: the bytes the kernel leaves free and a part of the handler frame.
 */
constexpr U kReturnSlot = 0x610;
/** Runs the callee on a copy of the registers, as a native routine that calls guest code does. */
static void on_copied_registers(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    R5900Context copy = *ctx;
    copy.pc = callee;
    rt->dispatchGuestBranch(ram, &copy,
                            {callee, 0, 0, PS2Runtime::GuestBranchKind::DirectCall, "copied"});
    ctx->pc = getRegU32(ctx, 31);
}
/** An interrupt inside guest code that a native routine runs on a copy of the registers leaves the
 *  stack of that code alone. The handler starts with a return address of zero and saves it. The
 *  callee holds its own return address at the place the handler would use below the outer stack. */
static void test_interrupt_in_copied_call(uint8_t *ram, R5900Context &c) {
    constexpr U adapter = base + 0x300, handler = base + 0x500;
    const U outer[] = {r(0, 31, 0, 16, 0, 33), (3u << 26) | (adapter >> 2), 0, r(0, 16, 0, 0, 0, 8),
                       0};
    const U body[] = {i(9, 29, 29, 0u - kReturnSlot),
                      i(43, 29, 31, 0),
                      i(9, 0, 8, 2),
                      i(9, 8, 8, 0u - 1),
                      i(5, 8, 0, 0u - 2), // the backward branch is the checkpoint
                      0,
                      i(35, 29, 31, 0),
                      ret,
                      i(9, 29, 29, kReturnSlot)};
    const U saves[] = {i(9, 29, 29, 0u - 0x20),
                       i(43, 29, 31, 0x10),
                       i(9, 0, 8, 1),
                       i(43, 0, 8, kInterruptMark),
                       ret,
                       i(9, 29, 29, 0x20)};
    std::memcpy(ram + base, outer, sizeof outer);
    std::memcpy(ram + callee, body, sizeof body);
    std::memcpy(ram + handler, saves, sizeof saves);
    g_ps2RecompiledFunctionTable[(adapter - base) / 4] = on_copied_registers;
    c.r[4] = _mm_cvtsi32_si128(1);
    c.r[5] = _mm_cvtsi32_si128(handler);
    assert(k_syscall("AddDmacHandler", &c));
    c.r[4] = _mm_cvtsi32_si128(1);
    assert(k_syscall("EnableDmac", &c));
    k_dmac_raise(1);
    c.pc = base;
    r5900_interpret(ram, &c, g_rt);
    assert(ram[kInterruptMark] == 1);
    assert(!c.pc && getRegU32(&c, 29) == kOuterStack);
}
/** The stack pointer that a guest function got from a host call. */
static U host_call_stack;
/** A host call from code on a copy of the registers goes below the stack of that copy. */
static void test_host_call_in_copied_call(uint8_t *ram, R5900Context &c) {
    constexpr U target = base + 0x520, inner_stack = kOuterStack - 0x1000;
    g_ps2RecompiledFunctionTable[(callee - base) / 4] = [](uint8_t *, R5900Context *ctx,
                                                           PS2Runtime *) {
        ctx->r[29] = _mm_cvtsi32_si128(int(inner_stack));
        k_call_guest(target, 0);
        ctx->pc = getRegU32(ctx, 31);
    };
    g_ps2RecompiledFunctionTable[(target - base) / 4] =
        [](uint8_t *, R5900Context *ctx, PS2Runtime *) { host_call_stack = getRegU32(ctx, 29); };
    assert(k_syscall("GetThreadId", &c)); // the first trap gives the kernel the registers
    on_copied_registers(ram, &c, g_rt);
    assert(host_call_stack && host_call_stack < inner_stack);
}
/** The semaphore that the thread of this test signals, and what its waiter got. */
static U waited_sema, wait_result;
/** A wait inside code on a copy of the registers answers in that copy and not in the outer ones. */
static void test_wait_in_copied_call(uint8_t *ram, R5900Context &c) {
    constexpr U signaller = base + 0x540, outer_result = 77;
    const U sema[] = {0, 1, 0, 0, 0, 0};
    std::memcpy(ram + descriptor, sema, sizeof sema);
    c.r[4] = _mm_cvtsi32_si128(descriptor);
    assert(k_syscall("CreateSema", &c));
    waited_sema = getRegU32(&c, 2);
    const U thread[] = {0, signaller, 0x10000, 0x4000, 0, 5, 0, 0};
    std::memcpy(ram + descriptor, thread, sizeof thread);
    assert(k_syscall("CreateThread", &c));
    g_ps2RecompiledFunctionTable[(signaller - base) / 4] = [](uint8_t *, R5900Context *ctx,
                                                              PS2Runtime *) {
        ctx->r[4] = _mm_cvtsi32_si128(int(waited_sema));
        assert(k_syscall("SignalSema", ctx));
    };
    g_ps2RecompiledFunctionTable[(callee - base) / 4] = [](uint8_t *, R5900Context *ctx,
                                                           PS2Runtime *) {
        ctx->r[2] = _mm_setzero_si128();
        ctx->r[4] = _mm_cvtsi32_si128(int(waited_sema));
        assert(k_syscall("WaitSema", ctx));
        wait_result = getRegU32(ctx, 2);
        ctx->pc = getRegU32(ctx, 31);
    };
    c.r[4] = c.r[2];
    assert(k_syscall("StartThread", &c));
    c.r[2] = _mm_cvtsi32_si128(outer_result);
    on_copied_registers(ram, &c, g_rt);
    assert(wait_result == waited_sema && getRegU32(&c, 2) == outer_result);
}
/** The kernel follows guest code onto a copy of the registers. */
static void test_copied_registers(uint8_t *ram, std::string_view name) {
    PS2Runtime rt(shim_imports());
    rt.rdram = ram;
    g_ram = ram;
    g_rt = &rt;
    dfs::sys::fake_diagnostics().realtime = false;
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount,
                r5900_interpret);
    k_set_core({r5900_interpret, r5900_resume});
    k_init();
    R5900Context c;
    c.r[29] = _mm_cvtsi32_si128(kOuterStack);
    if (name == "copied_interrupt") {
        test_interrupt_in_copied_call(ram, c);
    } else if (name == "copied_host_call") {
        test_host_call_in_copied_call(ram, c);
    } else {
        assert(name == "copied_wait");
        test_wait_in_copied_call(ram, c);
    }
    k_shutdown();
    g_ram = nullptr;
    g_rt = nullptr;
}

/** With the argument "field" the run holds the field case alone, because the kernel keeps its
 * thread and semaphore numbers for the life of the process. With "jump" it holds the jump case, and
 * with "copied_" and a name one case of guest code on a copy of the registers. */
int main(int argc, char **argv) {
    test_begin();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    if (argc > 1 && std::string_view(argv[1]) == "field") {
        test_field_without_core(ram.data());
        return test_finish();
    }
    if (argc > 1 && std::string_view(argv[1]) == "jump") {
        test_jump_outside(ram.data());
    }
    if (argc > 1 && std::string_view(argv[1]).starts_with("copied_")) {
        test_copied_registers(ram.data(), argv[1]);
        return test_finish();
    }
    auto imports = shim_imports();
    imports.kernel_trap = [](int n, R5900Context *c) {
        assert(n == 7);
        c->r[2] = _mm_cvtsi32_si128(42);
    };
    PS2Runtime rt(imports);
    rt.rdram = ram.data();
    test_guest_threads(ram.data(), rt);
    R5900Context c;
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount,
                r5900_interpret);
    auto run = [&](std::initializer_list<U> ops) {
        std::memcpy(ram.data() + base, ops.begin(), ops.size() * 4);
        c.pc = base;
        c.r[31] = _mm_setzero_si128();
        r5900_interpret(ram.data(), &c, &rt);
        assert(!c.pc && !c.in_delay_slot && !getRegU32(&c, 0));
    };
    auto reg = [&](int n) { return getRegU32(&c, n); };
    const auto instructions = c.insn_count;
    const auto ticks = c.cop0_count;
    run({0, ret, 0});
    assert(c.insn_count == instructions + 3 && c.cop0_count == ticks + 3);
    for (U segment : {0u, 0x80000000u, 0xa0000000u}) {
        c.r[9] = _mm_cvtsi32_si128(segment + PS2_RAM_SIZE - 4);
        run({i(9, 0, 10, -7), i(43, 9, 10, 0), ret, i(35, 9, 11, 0)});
        assert(_mm_cvtsi128_si64(c.r[11]) == -7);
        assert(!std::memcmp(ram.data() + PS2_RAM_SIZE - 4, &c.r[10], 4));
    }
    run({i(9, 0, 1, 3), i(9, 1, 1, -1), i(5, 1, 0, -2), i(9, 2, 2, 2), i(21, 0, 0, 1),
         i(9, 2, 2, 99), ret, r(0, 2, 2, 3, 0, 33)});
    assert(reg(2) == 6 && reg(3) == 12);
    run({i(9, 0, 3, 7), 12, ret, 0});
    assert(rt.syscalls == 1 && reg(2) == 42);
    run({r(16, 4, 2, 12, 0, 0), r(16, 0, 3, 12, 0, 0), ret, 0});
    assert(reg(3) == 42);
    for (unsigned offset = 0; offset < 8; offset++) {
        c.r[4] = _mm_set_epi64x(0x1122334455667788LL, 0xfedcba9887654321ULL);
        unsigned p = 256 + offset;
        std::fill_n(ram.data() + 255, 18, 0xcc);
        run({i(42, 0, 4, p + 3), i(46, 0, 4, p), i(34, 0, 5, p + 3), i(38, 0, 5, p), ret, 0});
        assert(reg(5) == reg(4) && ram[p - 1] == 0xcc && ram[p + 4] == 0xcc);
        assert(!std::memcmp(ram.data() + p, &c.r[4], 4));
        run({i(44, 0, 4, p + 7), i(45, 0, 4, p), i(26, 0, 6, p + 7), i(27, 0, 6, p), ret, 0});
        assert(!std::memcmp(&c.r[6], &c.r[4], 8) && ram[p + 8] == 0xcc);
    }
    run({i(31, 0, 4, 512), i(30, 0, 7, 512), i(43, 0, 4, 544), i(35, 0, 8, 544), ret, 0});
    assert(!std::memcmp(&c.r[7], &c.r[4], 16) && _mm_cvtsi128_si64(c.r[8]) == int32_t(reg(4)));
    c.f[1] = 2;
    c.f[2] = 3;
    c.f_acc = 4;
    run({r(17, 16, 2, 1, 3, 0), r(17, 16, 2, 1, 4, 2), r(17, 16, 2, 1, 5, 28),
         r(17, 16, 2, 1, 0, 52), i(17, 8, 1, 2), i(9, 0, 8, 1), i(9, 0, 8, 2), ret, 0});
    assert(c.f[3] == 5 && c.f[4] == 6 && c.f[5] == 10 && reg(8) == 1);
    c.r[1] = _mm_set_epi32(4, 3, 2, 1);
    c.r[2] = _mm_set_epi32(8, 7, 6, 5);
    run({r(28, 1, 2, 3, 0, 8), r(28, 1, 2, 4, 12, 9), r(28, 1, 2, 5, 14, 9), r(28, 1, 2, 6, 18, 41),
         ret, 0});
    assert(reg(3) == 6 && _mm_extract_epi32(c.r[3], 3) == 12);
    assert(reg(4) == 5 && c.lo == 5 && c.lo1 == 21 && _mm_extract_epi64(c.r[4], 1) == 21);
    assert(reg(5) == 5 && _mm_extract_epi32(c.r[5], 2) == 1 && _mm_extract_epi32(c.r[6], 2) == 7);
    c.r[1] = _mm_set_epi16(8, 7, 6, 5, 4, 3, 2, -1);
    c.r[2] = _mm_set1_epi16(3);
    run({r(28, 1, 2, 3, 28, 9), ret, 0});
    assert(int32_t(reg(3)) == -3 && _mm_extract_epi32(c.r[3], 3) == 21);
    assert((c.lo >> 32) == 6 && (c.hi1 >> 32) == 24);
    c.vu0_vf[1] = _mm_set1_ps(2);
    c.vu0_vf[2] = _mm_set1_ps(3);
    run({r(18, 24, 2, 1, 3, 40), r(18, 31, 2, 1, 4, 42), ret, 0});
    assert(c.vu0_vf[3][0] == 5 && c.vu0_vf[3][1] == 0 && c.vu0_vf[4][3] == 6);
    // COP1 and VU0 run on the PS2 float unit: no infinity from a zero divisor, and a chopped sum.
    c.f[1] = 1;
    c.f[2] = 0;
    run({r(17, 16, 2, 1, 3, 3), ret, 0});
    assert(std::bit_cast<U>(c.f[3]) == 0x7F7FFFFF);
    c.vu0_vf[1] = _mm_set1_ps(1);
    c.vu0_vf[2] = _mm_set1_ps(0x1.8p-24f);
    run({r(18, 31, 2, 1, 3, 40), ret, 0});
    assert(c.vu0_vf[3][0] == 1);

    // JAL reaches the actual native PowerOf2 with an argument set in the delay slot.
    assert(game_register_native_promotions("us-2.0"));
    constexpr U power = 0x2b48c0;
    assert(game_promote_lookup(power));
    run({(3u << 26) | (power >> 2), i(9, 0, 4, 17), i(9, 2, 9, 1), 8, 0});
    assert(reg(9) == 6);
    // A native adapter calls an unpromoted guest which returns directly to the outer caller.
    constexpr U adapter = base + 0x300;
    assert(game_promote_address(adapter, nested));
    U body[] = {i(9, 4, 2, 10), ret, i(9, 2, 2, 1)};
    std::memcpy(ram.data() + callee, body, sizeof body);
    c.r[10] = _mm_cvtsi32_si128(adapter);
    run({r(0, 10, 0, 31, 0, 9), i(9, 0, 4, 1), i(9, 2, 9, 1), 8, 0});
    assert(reg(9) == 13);
    run({(2u << 26) | (power >> 2), i(9, 0, 4, 17)});
    assert(reg(2) == 5);
    c.r[10] = _mm_cvtsi32_si128(power);
    run({r(0, 10, 0, 0, 0, 8), i(9, 0, 4, 8)});
    assert(reg(2) == 3);
    bool failed = false;
    try {
        run({19u << 26});
    } catch (const std::runtime_error &) {
        failed = true;
    }
    assert(failed);
    return test_finish();
}
