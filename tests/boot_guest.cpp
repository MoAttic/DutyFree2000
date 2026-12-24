// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic function table for exercising the real executable startup without a disc.
#include "client/in_events.h"
#include "client/in_public.h"
#include "client/snd_public.h"
#include "ps2_runtime.h"
#include "renderer/r_public.h"
#include "shim.h"
#include <algorithm>
#include <shimmy/runtime.h>

// Keys on one looping voice with a level of 512 and lets the kernel deliver fields for a while.
static void play_a_tone() {
    uint8_t blocks[32]{4, 4};
    std::fill_n(blocks + 2, 14, 0x22);
    std::copy_n(blocks, 16, blocks + 16);
    blocks[17] = 3;
    sound_spu_write(0, blocks, sizeof blocks);
    constexpr SoundCommand queue[] = {{1, 0x0980, 0x3fff}, {1, 0x0a80, 0x3fff}, {1, 0x0000, 0x3fff},
                                      {1, 0x0100, 0x3fff}, {1, 0x0200, 0x1000}, {1, 0x0300, 0x8000},
                                      {1, 0x0400, 0xc020}, {2, 0x1500, 1}};
    for (const auto &entry : queue)
        sound_command(entry.type, entry.reg, entry.value);
    constexpr uint64_t run_ns = 200000000;
    for (const uint64_t end = k_now_ns() + run_ns; k_now_ns() < end;)
        k_checkpoint();
}

static void entry(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    if (ram[4] == '+') {
        play_a_tone();
        // The space bar goes through the Input plugin, the engine and the game module to the pad.
        constexpr int space = 44;
        constexpr uint16_t cross = 1u << 14;
        host_input().key(space, true);
        dfs::renderer::pump_input();
        if (pad_held(~0ull) != cross)
            rt->exitCode = 4;
        host_input().key(space, false);
        dfs::renderer::pump_input();
        if (pad_held(~0ull) != 0)
            rt->exitCode = 5;
        SDL_CleanupTLS(); // the error text SDL kept for this thread
        return;
    }
    if (ctx->pc != 4 || ram[4] != 42 || ram != rt->rdram)
        rt->exitCode = 3;
}

PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[] = {entry};
const uint32_t g_ps2RecompiledFunctionTableBase = 4;
const uint32_t g_ps2RecompiledFunctionTableEnd = 8;
