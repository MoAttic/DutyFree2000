// SPDX-License-Identifier: GPL-3.0-or-later
// The body listeners run in play and stay quiet while the guest replays a demo, since what they do
// with a body would change the recorded simulation.
#include "dfs_check.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <cassert>
#include <cstring>
#include <vector>

constexpr uint32_t kTextBase = 0x200000, kTextEnd = 0x300000;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[(kTextEnd - kTextBase) / 4]{};
const uint32_t g_ps2RecompiledFunctionTableBase = kTextBase;
const uint32_t g_ps2RecompiledFunctionTableEnd = kTextEnd;

namespace {

// statsBodyPartHit of us-2.0, and the guest word that names what the replay is doing.
constexpr uint32_t kBodyPartHit = 0x002211A8, kReplayMode = 0x003AE2D4;

int heard = 0;

/** Stands in for the guest code of statsBodyPartHit: it only returns. */
void guest_body(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->pc = getRegU32(ctx, 31);
}

/** Records one hit on a body part while the replay word holds mode, and counts the listener. */
int hits_heard(std::vector<uint8_t> &ram, uint32_t mode) {
    PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    std::memcpy(ram.data() + kReplayMode, &mode, sizeof mode);
    heard = 0;
    game_promote_lookup(kBodyPartHit)(ram.data(), &ctx, &runtime);
    return heard;
}

void a_hit_in_play_is_heard(std::vector<uint8_t> &ram) {
    assert(hits_heard(ram, 0) == 1);
}

void a_hit_in_a_replay_is_not_heard(std::vector<uint8_t> &ram) {
    assert(hits_heard(ram, 1) == 0);
}

} // namespace

static int test_main() {
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    assert(game_register_native_promotions("us-2.0"));
    game_set_body_runner(guest_body);
    GameBodyHooks hooks{};
    hooks.hit = [](uint32_t, uint32_t, uint32_t) { ++heard; };
    game_set_body_hooks(hooks);
    a_hit_in_play_is_heard(ram);
    a_hit_in_a_replay_is_not_heard(ram);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
