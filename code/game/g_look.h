// SPDX-License-Identifier: GPL-3.0-or-later
// The view of a player as the host turns and hears it, for the native functions of the player and
// of the camera.
#pragma once
#include "g_guest.h"

/** Turns the view of a player by what its mouse did since the last player tick. */
void look_turn(GuestCall &call, uint32_t player);
/** Tells whether the camera of a player looks where its mouse turns it: from its own eyes, with the
 *  turn in its own hands, for player one in no demo. */
bool look_leads(const GuestCall &call, uint32_t player);
/** Tells the host where the view of a player ended up after its tick. */
void look_settled(const GuestCall &call, uint32_t player);
/** Tells the host that a player stands at a new start. */
void look_placed(const GuestCall &call, uint32_t player);
/** Tells the host that the camera cut to another mode. */
void look_cut();
