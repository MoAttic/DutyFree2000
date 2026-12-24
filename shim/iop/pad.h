// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "client/in_public.h"
#include "iop/iop_call.h"

/**
 * Starts the pad server and hooks its refresh to the vertical blank. The list is a script of frame
 * based entries `from:hold:input`, with `+` for buttons and axes `lx=0..255`, `ly=0..255`,
 * `rx=0..255` and `ry=0..255`. It returns the number of entries.
 */
int pad_init(const char *list, const char *window = nullptr);
/** Serves a call of a pad or multitap server and tells whether the id belongs to them. */
bool pad_serve(const IopCall &call);
/** The players the guest can see. */
inline constexpr unsigned kGuestPlayers = 4;
/** One pad as a step of the simulation gives it to the guest. */
struct GuestPad {
    bool connected = false;
    PadInput input;
};
/** Sets the pad the guest reads for a player from the next field on. The server reads nothing else,
 *  so a step that runs again sees the same pads. */
void pad_feed(unsigned player, const GuestPad &pad);
/** Refreshes the pad buffers of every open port for the new field. */
void pad_tick();
