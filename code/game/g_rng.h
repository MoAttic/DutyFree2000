// SPDX-License-Identifier: GPL-3.0-or-later
// The one seam of the game random number generator. Every native draw of the guest generator and
// every reseed goes through these functions, so a test or a replay can pin the seed and count the
// draws. The generator state stays in guest memory, as the guest reads it. Call from the guest
// thread only.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// One step of the generator. The seed keeps bit 32 of the rotated value, as the EE shifts do.
uint32_t game_rng_step(uint64_t *seed);
// Seeds the generator. The count of draws restarts. A pinned seed replaces the value the guest asks
// for.
void game_rng_seed(uint64_t *seed, uint32_t *count, uint32_t value);

// Pins every later seed to value, so a run replays the same draws whatever seed the guest derives
// from time.
void game_rng_pin(uint32_t value);
void game_rng_unpin(void);
// True and the value when a seed is pinned.
int game_rng_pinned(uint32_t *value);
// Draws made through the seam since the process began, for replay reports.
uint64_t game_rng_draws(void);

#ifdef __cplusplus
}
#endif
