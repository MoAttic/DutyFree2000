// SPDX-License-Identifier: GPL-3.0-or-later
// The characters that the host adds to the guest, as the native functions of several guest units
// call them.
#pragma once
#include "g_guest.h"
#include <optional>

/** Goes one character on from the one in the profile. The packs stand behind the last character of
 *  the disc. The guest knows its own, and for one it does not know it starts at the end. */
void cast_browse(GuestCall &call, bool forward);
/** Adds the characters of the host to the list that the players pick bots from. */
void cast_offer_bots(GuestCall &call);
/** Draws the character of a player on Character Select. From the confirm on the host shows one of
 *  its own. */
void cast_draw(GuestCall &call);
/** Poses the character of a stage after the guest animated the object of it. */
void cast_pose_stage(uint32_t object);
/** The memory that holds a voice of the host, for its name in guest memory. Nothing for a file of
 *  the disc. */
std::optional<uint32_t> cast_voice(const GuestCall &call, uint32_t name);
/** Makes the guest look for the voices of the host again. It remembers where it found a sound, and
 *  the memory of the voices holds another one by the next time. */
void cast_forget_voices(GuestCall &call);
