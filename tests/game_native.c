// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_native.h"
#include "g_promote.h"
#include <assert.h>

void native_entry(uint8_t *ram, struct R5900Context *ctx, struct PS2Runtime *rt) {
    assert(ctx && rt);
    ++ram[0];
}
