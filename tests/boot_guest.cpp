// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic function table for exercising the real executable startup without a disc.
#include "ps2_runtime.h"

static void entry(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    if (ctx->pc != 4 || ram[4] != 42 || ram != rt->rdram)
        rt->exitCode = 3;
}

PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[] = {entry};
const uint32_t g_ps2RecompiledFunctionTableBase = 4;
const uint32_t g_ps2RecompiledFunctionTableEnd = 8;
