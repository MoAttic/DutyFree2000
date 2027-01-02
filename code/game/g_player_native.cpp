// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_player_native.h"
#include "g_cam_native.h"
#include "g_look.h"

/** Runs the player tick of the guest with the view turned by the mouse, then tells the host where
 *  the view ended up. */
void PlayerUnit::playerTick() {
    const uint32_t player = camera_player(*this);
    if (player) {
        look_turn(*this, player);
    }
    runBody();
    if (player) {
        look_settled(*this, player);
    }
}

/** Places a player at a start, which every spawn and every teleport of the guest goes through. */
void PlayerUnit::playerSetStartPos() {
    const uint32_t player = arg(0);
    runBody();
    look_placed(*this, player);
}
