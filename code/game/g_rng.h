// SPDX-License-Identifier: GPL-3.0-or-later
// The random numbers of the game. MoTech owns the seed of the run and hands it to game_rng_reseed.
// The Shared record decides what the simulation sees and the Local stream serves the host alone.
// The guest generator keeps its own algorithm, since the guest reads its state from guest memory,
// and a seeded run gives it its seed out of the Shared record. Call from the guest thread only.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Restarts the Shared record and the Local stream from the seed of the run. A pinned run also
// replaces every seed the guest asks for with one value of the Shared record, so it replays the
// same draws whatever seed the guest derives from time.
void game_rng_reseed(uint64_t run_seed, int pinned);
// True and the value when the guest seed is pinned.
int game_rng_pinned(uint32_t *value);
// Draws from the Local stream, which never touches the simulation.
uint32_t game_rng_local(void);

// One step of the guest generator. The seed keeps bit 32 of the rotated value, as the EE shifts do.
uint32_t game_rng_step(uint64_t *seed);
// Seeds the guest generator. The count of draws restarts.
void game_rng_seed(uint64_t *seed, uint32_t *count, uint32_t value);
/** The bytes of the Shared record in a saved state. */
enum { kGameRngSharedBytes = 24 };
/** What a saved state holds of the generators: the Shared record and the guest seed. The Local
 *  stream never touches the simulation and stays out. */
typedef struct GameRngState {
    uint8_t shared[kGameRngSharedBytes];
    uint32_t guest_seed;
    uint32_t pinned;
    uint64_t draws;
} GameRngState;
// Copies the state out. False when the record cannot be written.
bool game_rng_save(GameRngState *state);
// Takes a state over. False leaves everything as it was.
bool game_rng_load(const GameRngState *state);
// The Shared record of the simulation.
struct MoTechSharedRandom *game_rng_shared(void);
// Guest draws made through the seam since the process began, for replay reports.
uint64_t game_rng_draws(void);

#ifdef __cplusplus
}
#endif
