// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_look.h"
#include "client/in_public.h"
#include "g_public.h"
#include "iop/pad.h"
#include <cmath>
#include <utility>

namespace dfs::look {
namespace {
SeatOf g_seat_of;

/** The mouse look behind a guest controller, null for one that no local seat holds. */
binding::MouseLook *look_of(uint32_t controller) {
    const unsigned player = pad_player(controller);
    const auto seat = player < kGuestPlayers ? g_seat_of(player) : std::nullopt;
    return seat ? &binding::pads().look(*seat) : nullptr;
}

/** Tells whether every number of a view is one. A player that is not set up yet has none. */
bool usable(const GameView &view) {
    return std::isfinite(view.heading) && std::isfinite(view.pitch) && std::isfinite(view.zoom);
}

GameLookTurn take(uint32_t controller) {
    const LookTurn turn = pad_take_look(controller);
    return {turn.yaw, turn.pitch};
}

void settled(const GameView &view) {
    if (binding::MouseLook *look = look_of(view.controller); look && usable(view)) {
        look->settle({view.heading, view.pitch, view.zoom});
    }
}

void placed(const GameView &view) {
    (void)pad_take_look(view.controller); // it was meant for the view before
    if (binding::MouseLook *look = look_of(view.controller); look && usable(view)) {
        look->place({view.heading, view.pitch, view.zoom});
    }
}

void cut() {
    pad_drop_looks();
    binding::pads().cut_looks();
}
} // namespace

void start(SeatOf seat_of) {
    g_seat_of = std::move(seat_of);
    game_set_look_hooks({take, settled, placed, cut});
}

void stop() {
    game_set_look_hooks({});
    g_seat_of = nullptr;
}

MoTechLookRotation late() {
    return binding::pads().look(0).late();
}
} // namespace dfs::look
