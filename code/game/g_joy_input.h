// SPDX-License-Identifier: GPL-3.0-or-later
// The pads of a step as the simulation gives them to the joy unit, and the turns of the mouse that
// wait for a player tick. The joy unit reads nothing else, so a step that runs again sees the same
// pads.
#pragma once
#include "g_public.h"
#include <cstdint>

/** The players the guest can see. */
inline constexpr unsigned kGuestPlayers = 4;
/** The stick axes of a pad: right x, right y, left x and left y. */
inline constexpr unsigned kGamePadAxes = 4;
/** The byte of a stick at rest. */
inline constexpr uint8_t kGamePadRest = 128;

/** One pad as a step of the simulation gives it to the guest. */
struct GamePad {
    bool connected = false;
    uint16_t buttons = 0;
    uint8_t axes[kGamePadAxes] = {kGamePadRest, kGamePadRest, kGamePadRest, kGamePadRest};
    GameLookTurn look{};
};

/** The pad of a player, what its view still has to turn, and the fields since a player tick took
 *  that. */
struct GamePadSeat {
    GamePad pad{};
    GameLookTurn waiting{};
    uint32_t fields = 0;
};

/** The seat of every player, which a saved state holds. */
inline GamePadSeat g_pad_seats[kGuestPlayers];

/** Sets the pad that the guest reads for a player from the next field on. Throws for a player that
 *  the guest cannot see. */
void game_feed_pad(unsigned player, const GamePad &pad);
/** The player on a guest controller, or kGuestPlayers for one that nobody holds. */
unsigned game_pad_player(uint32_t controller);
/** How many pads a port takes: four with a multitap and one without. */
uint32_t game_pad_slots(uint32_t port);
/** Takes what the view of the player on a guest controller has to turn since the last call. A turn
 *  that no player tick takes for a while is dropped, so a pause never ends in a jump. */
GameLookTurn game_take_look(uint32_t controller);
/** Drops what waits for every player, since the guest placed or cut a view. */
void game_drop_looks();

/** Runs the small and the large motor of the pad of a player. */
using GameRumble = void (*)(unsigned player, uint8_t small, uint8_t large);
/** Installs the rumble of the host, or takes it away with null. */
void game_set_rumble(GameRumble rumble);
/** Runs the motors of a player when the host has a rumble. */
void game_rumble(unsigned player, uint8_t small, uint8_t large);
