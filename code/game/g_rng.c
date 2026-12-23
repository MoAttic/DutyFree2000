// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_rng.h"

static int g_pinned;
static uint32_t g_pin_value;
static uint64_t g_draws;

/** The bit the EE shifts keep of the rotated seed, the left and right shifts and the mask. */
static const unsigned kSeedCarryShift = 32;
static const unsigned kSeedLeftShift = 12;
static const unsigned kSeedRightShift = 20;
static const uint64_t kSeedRightMask = 0xfff;

// The EE shifts keep bit 32 of the rotated seed in memory.
/** Advances the seed one step and gives the next random value. */
uint32_t game_rng_step(uint64_t *seed) {
    ++g_draws;
    uint64_t x = ((*seed & 1) << kSeedCarryShift) | ((uint32_t)(*seed >> 1));
    x ^= (uint32_t)(*seed << kSeedLeftShift);
    *seed = x ^ ((x >> kSeedRightShift) & kSeedRightMask);
    return (uint32_t)*seed;
}

/** Seeds the generator, using the pinned seed when one is set, and restarts the draw count. */
void game_rng_seed(uint64_t *seed, uint32_t *count, uint32_t value) {
    *count = 0;
    *seed = (uint64_t)(g_pinned ? g_pin_value : value) + 1;
}

/** Pins every later seed to one value. */
void game_rng_pin(uint32_t value) {
    g_pinned = 1;
    g_pin_value = value;
}

/** Lets later seeds follow the value the guest asks for again. */
void game_rng_unpin(void) {
    g_pinned = 0;
}

/** Tells whether a seed is pinned and writes the pinned value when it is. */
int game_rng_pinned(uint32_t *value) {
    if (g_pinned && value) {
        *value = g_pin_value;
    }
    return g_pinned;
}

/** Gives the number of draws made through the seam so far. */
uint64_t game_rng_draws(void) {
    return g_draws;
}
