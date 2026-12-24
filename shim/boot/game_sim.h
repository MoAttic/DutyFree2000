// SPDX-License-Identifier: GPL-3.0-or-later
// The game as MoTech steps it. One tick is one guest field. Each player gives one MoTech command,
// and the guest pads read nothing else. The offline game, a lockstep match and a rollback match all
// run this one path.
#pragma once
#include "qcommon/com_engine.h"
#include "sys/sys_motech.h"
#include "sys/sys_state.h"
#include <cstdint>

struct PadInput;

namespace dfs::sim {
/** The cvar with the sync tier: 0 steps the guest directly, 1 is lockstep and 3 is rollback. */
inline constexpr const char *kTierCvar = "sim_tier";

/** Turns the pad of a player into the command of a tick. */
MoTechMoveCmd command_of(const PadInput &pad, uint64_t tick);
/** Turns a command back into the pad it came from. */
PadInput pad_of(const MoTechMoveCmd &cmd);

/** The simulation callbacks of the game. They serve lockstep and rollback. The guest has no move
 *  step of its own, so predict is not among them. */
const MoTechSimOps &ops();

/** Declares the tier cvar. Call it before the settings file runs. */
void declare(Engine &engine);
/** Starts at tick zero with the tier of the cvar. Throws when a tier needs the clock of the work
 * and the run uses the host clock. */
void start(Engine &engine);
/** Runs the next tick. The engine calls it from C, so a failure is kept for check. */
void tick() noexcept;
/** Throws the failure of a tick, if there was one. */
void check();
/** Frees the match. */
void stop();
} // namespace dfs::sim
