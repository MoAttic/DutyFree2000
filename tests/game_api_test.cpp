// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "ps2_syscalls.h"
#include "shim.h"
#include <cassert>

static void entry(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    assert(ctx->pc == 4 && rt->rdram == ram);
    rt->Store32(ram, ctx, 0x70000000, 42);
    assert(rt->Load32(ram, ctx, 0x70000000) == 42);
    rt->handleSyscall(ram, ctx, 0);
    ps2_syscalls::sceSifCallRpc(ram, ctx, rt);
    ram[0] = static_cast<uint8_t>(ctx->pc);
}

PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[] = {entry, nullptr};
const uint32_t g_ps2RecompiledFunctionTableBase = 4;
const uint32_t g_ps2RecompiledFunctionTableEnd = 12;

static void wrapped_upload() {
    gs_init();
    gs_reg[R_BITBLTBUF] = 1ull << 48;
    gs_reg[R_TRXREG] = 8 | (1ull << 32);
    // Set the transfer direction, then send two image words across the VU wrap.
    alignas(16) uint64_t packet[2048]{};
    packet[2040] = (1ull << 60) | 1;
    packet[2041] = 0xe;
    packet[2043] = R_TRXDIR;
    packet[2044] = (2ull << 58) | 0x8002;
    packet[2046] = 1 | (2ull << 32);
    packet[2047] = 3 | (4ull << 32);
    packet[0] = 5 | (6ull << 32);
    packet[1] = 7 | (8ull << 32);
    vu1_xgkick(reinterpret_cast<const uint8_t *>(packet), 1020);
    dfs::gs::drain();
    for (unsigned x = 0; x < 8; ++x)
        assert(gs_px_read(PSMCT32, 0, 1, x, 0) == x + 1);
}

static int test_main() {
    // The fixture supplies a small synthetic table, so the versioned promotions stay off.
    dfs::sys::fake_diagnostics().native_promote = false;
    wrapped_upload();
    static_assert(PS2_RAM_SIZE == 33554432);
    assert(!GetGameAPI({}));
    auto host = shim_imports();
    host.kernel_trap = [](int number, R5900Context *ctx) {
        assert(number == 0);
        ctx->pc = 17;
    };
    host.sif_call = [](uint32_t id, uint32_t fn, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                       uint32_t arg) {
        assert(id == 0 && fn == 0 && arg == 0);
        return true;
    };
    auto game = GetGameAPI(host);
    assert(game);
    host.mmio_write = nullptr;
    assert(!GetGameAPI(host));
    uint8_t ram[40]{};
    assert(game->boot(nullptr, 4) && game->boot(ram, 0) && game->boot(ram, 5));
    assert(game->boot(ram, 8) && game->boot(ram, 12));
    assert(game->boot(ram, 4) == 0 && ram[0] == 17);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
