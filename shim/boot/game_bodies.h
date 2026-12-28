// SPDX-License-Identifier: GPL-3.0-or-later
// The dead and the struck characters as MoTech ragdolls, through the MoTech character blend. After
// a kill the body follows its death clip, on the ground and in the air, to the release mark of the
// clip. There a ragdoll is built from the bones the guest animates and driven towards the running
// death animation with falling strength, the struck limb first, while the weapon or an explosion
// throws it. A hit that does not kill weakens the struck limb for a moment. The pose goes into the
// bone matrices of that character right after the guest rebuilt them, so the guest draws it like
// any other pose. A dead character leaves a corpse, a copy that the guest fades while the character
// starts a new life, and the ragdoll goes on to move that copy. Every value a tick decides is in
// the saved state. Off, no guest byte changes.
#pragma once
#include "sys/sys_motech.h"
#include "sys/sys_state.h"
#include <cstddef>
#include <optional>

extern "C" {
#include <motech/character_blend.h>
#include <motech/death_handoff.h>
}

namespace dfs::bodies {
/** The most ragdolls at once. The oldest one gives way to a dead one. */
inline constexpr size_t kMaxBodies = 32;
/** The most corpses held back from their fade at once. The guest has 30 corpse records, and it
 *  needs some for the corpses it is fading. The oldest one is faded when there are more. */
inline constexpr size_t kMaxHeldCorpses = 22;
/** The seconds a corpse lies before the guest fades it, unless it is told otherwise. */
inline constexpr int kDefaultCorpseFade = 600;
/** The number of seconds that never fades a corpse. */
inline constexpr int kNeverFade = -1;
/** The collision bits of the level. */
inline constexpr uint16_t kWorldGroup = 1u << 0;

/** The Physics plugin of the engine, which lives as long as the process. Throws when it cannot
 *  start. */
const MoTechPhysicsApi &plugin();
/** The release marks of the death clips, as data/death_clips.tsv lists them. */
const MoTechDeathProfile &death_marks();
/** The collision steps a world takes in one tick at a rate. */
uint32_t collision_steps(MoTechTickRate rate);
/** Opens a world at a tick rate that holds the level and listens for nothing. Throws when the
 *  world cannot open. */
void open(MoTechTickRate rate);
/** Opens a world at a tick rate and listens for hits, kills and explosions. */
void start(MoTechTickRate rate);
/** Stops listening and frees the world. */
void stop();
/** Sets the seconds a corpse lies before the guest fades it: kNeverFade keeps it and 0 keeps the
 *  timing of the console. Call it after start, with the same value on every machine of a match. */
void keep_corpses(int seconds);
/** Tells whether kills turn into ragdolls now. */
bool listening();
/** Hands every held corpse back to its fade and stops the ragdolls. */
void retire();
/** Moves the ragdolls by one tick, after the guest ran its field. */
void step();
/** The world with the level of the guest standing in it, read once in each tick. Empty without a
 *  world or without a readable level. */
std::optional<MoTechCharacterWorld> ground();
/** The ragdolls that move now. */
size_t count();
/** The ragdolls among them that sleep and cost the step nothing. */
size_t asleep();
/** Tells whether the death of a character has an object: its clip up to the release, and its
 *  ragdoll after it. */
bool moves(uint32_t object);
/** Moves the world, the ragdolls, their blends and the poses they start from. */
void walk(guest::StateIo &io);
} // namespace dfs::bodies
