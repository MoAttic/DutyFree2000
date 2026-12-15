// SPDX-License-Identifier: GPL-3.0-or-later
#include "ps2_syscalls.h"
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

int main() {
    static_assert(PS2_RAM_SIZE == 33554432);
    assert(!GetGameAPI({}));
    auto host = shim_imports();
    host.kernel_trap = [](int number, R5900Context *ctx) {
        assert(number == 0);
        ctx->pc = 17;
    };
    host.sif_call = [](uint32_t id, uint32_t fn, uint32_t, uint32_t, uint32_t, uint32_t,
                       uint32_t, uint32_t arg) {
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
}
