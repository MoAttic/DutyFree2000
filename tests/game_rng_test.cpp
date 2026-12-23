// SPDX-License-Identifier: GPL-3.0-or-later
// The game generator seam: one seedable, replayable source of draws.
#include "dfs_check.h"
#include "g_rng.h"
#include "g_util.h"
#include <cassert>
#include <cstdio>
#include <vector>

static std::vector<uint32_t> run(uint32_t value, int n) {
    uint64_t seed;
    uint32_t count;
    game_rng_seed(&seed, &count, value);
    std::vector<uint32_t> out;
    for (int i = 0; i < n; ++i)
        out.push_back(util_newrnd(&seed, &count));
    assert(count == uint32_t(n));
    return out;
}

static int test_main() {
    // The first draw of seed 0 is the matched value, and the util entry points are the same
    // generator.
    uint64_t seed;
    uint32_t count = 7;
    game_rng_seed(&seed, &count, 0);
    assert(seed == 1 && count == 0);
    assert(game_rng_step(&seed) == 0x1000);
    uint64_t other = 1;
    assert(util_newrnd2(&other) == 0x1000 && other == seed);

    // The same seed replays the same draws, and a different seed does not.
    const auto first = run(1234, 500);
    assert(run(1234, 500) == first);
    assert(run(1235, 500) != first);

    // A pinned seed replaces whatever the guest asks for, so a problem spot replays whatever the
    // clock said.
    uint32_t pinned = 0;
    assert(!game_rng_pinned(&pinned));
    game_rng_pin(1234);
    assert(game_rng_pinned(&pinned) && pinned == 1234);
    assert(run(99, 500) == first);
    assert(run(0xFFFFFFFFu, 500) == first);
    game_rng_unpin();
    assert(!game_rng_pinned(nullptr));
    assert(run(99, 500) != first);

    // Draws are counted through the seam.
    const uint64_t before = game_rng_draws();
    run(5, 10);
    assert(game_rng_draws() == before + 10);
    std::printf("game rng ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
