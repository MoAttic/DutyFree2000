// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_rng.h"

static int g_pinned;
static uint32_t g_pin_value;
static uint64_t g_draws;

// The EE shifts keep bit 32 of the rotated seed in memory.
uint32_t game_rng_step(uint64_t *seed) {
    ++g_draws;
    uint64_t x = ((*seed & 1) << 32) | ((uint32_t)(*seed >> 1));
    x ^= (uint32_t)(*seed << 12);
    *seed = x ^ ((x >> 20) & 0xfff);
    return (uint32_t)*seed;
}

void game_rng_seed(uint64_t *seed, uint32_t *count, uint32_t value) {
    *count = 0;
    *seed = (uint64_t)(g_pinned ? g_pin_value : value) + 1;
}

void game_rng_pin(uint32_t value) {
    g_pinned = 1;
    g_pin_value = value;
}

void game_rng_unpin(void) {
    g_pinned = 0;
}

int game_rng_pinned(uint32_t *value) {
    if (g_pinned && value)
        *value = g_pin_value;
    return g_pinned;
}

uint64_t game_rng_draws(void) {
    return g_draws;
}
