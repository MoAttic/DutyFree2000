// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "ps2_runtime.h"
#include <cassert>

extern "C" void native_entry(uint8_t *, R5900Context *, PS2Runtime *);

constexpr uint32_t first = 0x00202d88;
constexpr uint32_t last = 0x00202ff0;
constexpr size_t slots = (last - first) / 4 + 1;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[slots]{};
const uint32_t g_ps2RecompiledFunctionTableBase = first;
const uint32_t g_ps2RecompiledFunctionTableEnd = last + 4;

static void fallback(uint8_t *ram, R5900Context *ctx, PS2Runtime *) {
    ++ram[1];
    ctx->pc = 0;
}

static int test_main() {
    // The fixture supplies a small synthetic table, so the versioned promotions stay off.
    dfs::sys::fake_diagnostics().native_promote = false;
    g_ps2RecompiledFunctionTable[0] = fallback;
    g_ps2RecompiledFunctionTable[slots - 1] = fallback;
    auto host = shim_imports();
    auto game = GetGameAPI(host);
    assert(game);
    PS2Runtime runtime(host);
    R5900Context ctx;
    uint8_t ram[2]{};
    auto call = [&](uint32_t target) {
        return runtime.dispatchGuestBranch(ram, &ctx, target, 0, 0,
                                           PS2Runtime::GuestBranchKind::DirectCall, "test");
    };

    assert(game_promote_select("us-2.0"));
    assert(!game_promote_address(first, nullptr));
    assert(!game_promote_address(first + 1, native_entry));
    assert(!game_promote_address(first - 4, native_entry));
    assert(!game_promote_address(last + 4, native_entry));
    assert(!game_promote_symbol(nullptr, native_entry));
    assert(!game_promote_symbol("missing", native_entry));
    assert(game_promote_address(first, native_entry));
    assert(!game_promote_address(first, fallback));
    assert(game->boot(ram, first | 0x80000000) == 0 && ram[0] == 1);
    assert(call(first | 0xa0000000) && ram[0] == 2 && ram[1] == 0);
    assert(game->boot(ram, last) == 0 && ram[1] == 1);
    assert(call(last) && ram[1] == 2 && runtime.guestCalls == 2);
    assert(game_promote_address(first + 4, native_entry));
    assert(game->boot(ram, first + 4) == 0 && ram[0] == 3);
    game_promote_clear();

    auto verify = [&](const char *version, uint32_t target, uint32_t other) {
        assert(game_promote_select(version));
        assert(!game_promote_lookup(target));
        assert(game_promote_symbol("joyNum", native_entry));
        assert(!game_promote_address(target, fallback));
        assert(game_promote_lookup(target) == native_entry && !game_promote_lookup(other));
        ram[0] = ram[1] = 0;
        assert(game->boot(ram, target) == 0 && ram[0] == 1);
        assert(call(target) && ram[0] == 2);
        assert(call(other) && ram[1] == 1);
    };
    verify("us-2.0", last, first);
    verify("us-1.1", first, last);
    verify("eu", last, first);
    assert(!game_promote_select("unknown") && !game_promote_lookup(last));
    assert(!game_promote_symbol("joyNum", native_entry));
    assert(game_promote_select("us-1.1") && game_promote_lookup(first) == native_entry);
    game_promote_clear();
    assert(game_promote_select("eu") && !game_promote_lookup(last));
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
