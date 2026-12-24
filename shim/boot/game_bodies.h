// SPDX-License-Identifier: GPL-3.0-or-later
// The dead characters as MoTech ragdolls. A kill builds a ragdoll from the bones the guest
// animates. While it lasts its pose goes into the bone matrices of that character right after the
// guest rebuilt them, so the guest draws it like any other pose. Off, no guest byte changes.
#pragma once
#include "sys/sys_motech.h"
#include "sys/sys_state.h"
#include <cstddef>

extern "C" {
#include <motech/physics.h>
}

namespace dfs::bodies {
/** The most dead characters that move at once. The oldest one gives way. */
inline constexpr size_t kMaxBodies = 14;

/** The Physics plugin of the engine, which lives as long as the process. Throws when it cannot
 *  start. */
const MoTechPhysicsApi &plugin();
/** Opens a world at a tick rate and listens for kills. Throws when the world cannot open. */
void start(MoTechTickRate rate);
/** Stops listening and frees the world. */
void stop();
/** Moves the ragdolls by one tick, after the guest ran its field. */
void step();
/** The ragdolls that move now. */
size_t count();
/** Tells whether a ragdoll moves an object. */
bool moves(uint32_t object);
/** Moves the world, the ragdolls and the poses they start from. */
void walk(guest::StateIo &io);
} // namespace dfs::bodies
