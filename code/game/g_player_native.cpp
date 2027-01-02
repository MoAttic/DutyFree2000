// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_player_native.h"
#include "g_cam_native.h"
#include "g_look.h"
#include "sys/sys_public.h"
extern "C" {
#include "g_system.h"
}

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

/** Gives a player its part of the screen, for any number of local players. The guest had none past
 *  four, and it left dark lines between the parts. */
void PlayerUnit::playerSetWindow() {
    const auto &screen = *memory<GameWindow>(globals.window);
    auto &player = *memory<PlayerWindow>(arg(0));
    const dfs::sys::Rect view = dfs::sys::split_view({screen.sx.size, screen.sy.size},
                                                     word(globals.local_count), player.index);
    player.left = view.x;
    player.top = view.y;
    player.right = view.x + view.w - 1;
    player.bottom = view.y + view.h - 1;
    if (player.index >= word(globals.local_count)) {
        // The guest blackens a place without a player from outside of its left and top edges.
        player.left += kFrameReach;
        player.top += 1;
    }
}
