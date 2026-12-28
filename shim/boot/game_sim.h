// SPDX-License-Identifier: GPL-3.0-or-later
// The game as MoTech steps it. One tick is one guest field. Each player gives one MoTech command,
// and the guest pads read nothing else. The offline game, a lockstep match and a rollback match all
// run this one path.
#pragma once
#include "qcommon/com_engine.h"
#include "sys/sys_motech.h"
#include "sys/sys_state.h"
#include <cstdint>
#include <string>

struct PadInput;

namespace dfs::sim {
/** The cvar with the sync tier: 0 steps the guest directly, 1 is lockstep and 3 is rollback. A
 * match over the network plays rollback with 3 and lockstep with the others. */
inline constexpr const char *kTierCvar = "sim_tier";

/** The cvar that turns a kill into a ragdoll. Every machine of a match has the same value. */
inline constexpr const char *kRagdollCvar = "g_ragdoll";
/** The cvar with the seconds a corpse lies before the guest fades it: -1 never fades it and 0
 *  keeps the timing of the console. It works with kRagdollCvar on. Every machine of a match has the
 *  same value. */
inline constexpr const char *kCorpseFadeCvar = "g_corpsefade";
/** The cvar that keeps the feet of a character above its floor. A match has it off. */
inline constexpr const char *kFootIkCvar = "g_footik";
/** The cvars of a match: 0 plays alone, 1 hosts and 2 joins, then who plays and where. */
inline constexpr const char *kNetModeCvar = "net_mode";
inline constexpr const char *kNetPlayersCvar = "net_players";
inline constexpr const char *kNetSeatsCvar = "net_seats";
inline constexpr const char *kNetPortCvar = "net_port";
inline constexpr const char *kNetAddressCvar = "net_address";
/** The passphrase of a match. It is never written to the settings file. */
inline constexpr const char *kNetPassphraseCvar = "net_passphrase";

/** Turns the ragdolls on or off and sets the corpse fade of the running simulation. Before start
 *  there is nothing to do, since start reads the cvars. Returns why it cannot, empty when done. */
std::string apply_bodies(bool ragdoll, int corpse_fade);

/** Turns the pad of a player into the command of a tick. */
MoTechMoveCmd command_of(const PadInput &pad, uint64_t tick);
/** Turns a command back into the pad it came from. */
PadInput pad_of(const MoTechMoveCmd &cmd);

/** The simulation callbacks of the game with its state parts, which the game module hands to the
 *  engine as well. They serve lockstep and rollback. The guest has no move step of its own, so
 *  predict is not among them. */
const MoTechSimOps &ops();

/** Declares the cvars of the simulation. Call it before the settings file runs. */
void declare(Engine &engine);
/** Starts at tick zero with the tier of the cvar. Throws when a tier needs the clock of the work
 * and the run uses the host clock. */
void start(Engine &engine);
/** Runs the next tick. The engine calls it from C, so a failure is kept for check. */
void tick() noexcept;
/** Throws the failure of a tick, if there was one. */
void check();
/** Tells whether the run is a match with other machines. */
bool networked();
/** The digests of other machines that were equal to the own one so far. */
uint64_t digests_equal();
/** The digest of a tick of a match that no late command can change. */
struct Settled {
    uint64_t tick = 0, digest = 0;
    bool held = false;
};
/** The newest settled digest of the match. Nothing is held before the first one. */
Settled settled();
/** The ticks of the match that ran again because a guess was wrong. */
uint64_t corrected();
/** The ticks that ran. */
uint64_t ticks();
/** Frees the match. */
void stop();
} // namespace dfs::sim
