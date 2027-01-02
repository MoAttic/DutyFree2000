// SPDX-License-Identifier: GPL-3.0-or-later
// The room draw of the host inside the one of the guest, as the native functions of several guest
// units call it.
#pragma once
#include "g_guest.h"
#include "g_public.h"

/** Asks who draws the rooms of this tick. */
void rooms_begin_tick();
/** Tells the host what a view shows and begins the world of it. */
void rooms_begin_view(GuestCall &call);
/** Ends the room draw of a view. */
void rooms_end_view();
/** Ends the world of a view. What the guest draws from here on stands still. */
void rooms_end_world(GuestCall &call);
/** Names the host's draw of a room where the guest would draw it, then lets the guest draw the
 *  props that stand in it. */
void rooms_draw(GuestCall &call);
/** Fills the camera of the current player into a shot. False while there is none. */
bool shot_camera(const GuestCall &call, GameRoomShot &shot);
