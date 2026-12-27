// SPDX-License-Identifier: GPL-3.0-or-later
// A player one that the host steers, for demos and captures. It reads where the characters stand
// and turns, walks and fires at the nearest one through the pad, as a person would, and it turns to
// watch each one that falls nearby. It is not the AI of the guest and it changes no guest byte. It
// hears the characters through the listener of the ragdolls, so it needs them on.
#pragma once
#include "client/in_public.h"
#include <cstdint>

namespace dfs::botplayer {
/** The cvar that lets the host steer player one. */
inline constexpr const char *kCvar = "g_botplayer";
/** Gives the guest address of the pointer to the current player, zero without one. */
using PlayerPointer = uint32_t (*)();
/** Starts steering with no character known. */
void start(PlayerPointer player);
/** Stops steering and forgets every character. */
void stop();
/** Hears that the guest animated the character of a prop. Shown is true when a viewport draws it,
 *  which is the nearest thing to a line of sight that the host has. */
void heard(uint32_t prop, bool shown);
/** Replaces the pad of player one while the guest has a player and another character is heard. It
 *  leaves the pad as it is in menus and whenever it is not started. Call it once in each tick. */
void drive(PadInput &pad);
} // namespace dfs::botplayer
