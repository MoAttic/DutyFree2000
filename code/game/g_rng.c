// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_rng.h"
#include <motech/shared_random.h>

/** The call sites that draw keyed numbers from the Shared record. */
enum SharedTag { SHARED_TAG_GUEST_SEED = 1 };

/** The label of the Local stream. */
static const char kLocalLabel[] = "df2000.local";

static MoTechSharedRandom g_shared;
static MoTechRng g_local;
static bool g_pinned;
static uint32_t g_guest_seed;
static uint64_t g_draws;

/** The bit the EE shifts keep of the rotated seed, the left and right shifts and the mask. */
static const unsigned kSeedCarryShift = 32;
static const unsigned kSeedLeftShift = 12;
static const unsigned kSeedRightShift = 20;
static const uint64_t kSeedRightMask = 0xfff;

/** Starts both MoTech layers from the seed of the run and takes the guest seed out of Shared. */
void game_rng_reseed(uint64_t run_seed, int pinned) {
    motech_shared_random_start(&g_shared, run_seed);
    motech_rng_seed(&g_local, run_seed, motech_rng_key(kLocalLabel));
    MoTechRng guest =
        motech_shared_random_keyed(&g_shared, g_shared.step, 0, SHARED_TAG_GUEST_SEED);
    g_guest_seed = motech_rng_next_u32(&guest);
    g_pinned = pinned != 0;
}

/** Tells whether the guest seed is pinned and writes the value when it is. */
int game_rng_pinned(uint32_t *value) {
    if (g_pinned && value) {
        *value = g_guest_seed;
    }
    return g_pinned;
}

/** Draws the next value of the Local stream. */
uint32_t game_rng_local(void) {
    return motech_rng_next_u32(&g_local);
}

// The EE shifts keep bit 32 of the rotated seed in memory.
/** Advances the guest seed one step and gives the next random value. */
uint32_t game_rng_step(uint64_t *seed) {
    ++g_draws;
    uint64_t x = ((*seed & 1) << kSeedCarryShift) | ((uint32_t)(*seed >> 1));
    x ^= (uint32_t)(*seed << kSeedLeftShift);
    *seed = x ^ ((x >> kSeedRightShift) & kSeedRightMask);
    return (uint32_t)*seed;
}

/** Seeds the guest generator, with the pinned seed in a seeded run, and restarts the draw count. */
void game_rng_seed(uint64_t *seed, uint32_t *count, uint32_t value) {
    *count = 0;
    *seed = (uint64_t)(g_pinned ? g_guest_seed : value) + 1;
}

/** Gives the number of guest draws made through the seam so far. */
uint64_t game_rng_draws(void) {
    return g_draws;
}
