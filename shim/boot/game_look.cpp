// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_look.h"
#include "client/in_public.h"
#include "g_joy_input.h"
#include "g_public.h"
#include <cmath>
#include <utility>

namespace dfs::look {
namespace {
SeatOf g_seat_of;

/** The mouse look behind a guest controller, null for one that no local seat holds. */
binding::MouseLook *look_of(uint32_t controller) {
    const unsigned player = game_pad_player(controller);
    const auto seat = player < kGuestPlayers ? g_seat_of(player) : std::nullopt;
    return seat ? &binding::pads().look(*seat) : nullptr;
}

/** Tells whether every number of a view is one. A player that is not set up yet has none. */
bool usable(const GameView &view) {
    return std::isfinite(view.heading) && std::isfinite(view.pitch) && std::isfinite(view.zoom);
}

/** The view of the guest as the input side takes it. */
GuestView seen(const GameView &view) {
    return {view.heading, view.pitch, view.zoom, view.aiming};
}

/** Lets the look go on from where the guest ended its tick. */
void settled(const GameView &view) {
    if (binding::MouseLook *look = look_of(view.controller); look && usable(view)) {
        look->settle(seen(view));
    }
}

/** Starts the look again at a spawn or a teleport. */
void placed(const GameView &view) {
    (void)game_take_look(view.controller); // it was meant for the view before
    if (binding::MouseLook *look = look_of(view.controller); look && usable(view)) {
        look->place(seen(view));
    }
}

/** Starts every look again when the camera cuts. */
void cut() {
    game_drop_looks();
    binding::pads().cut_looks();
}
} // namespace

void start(SeatOf seat_of) {
    g_seat_of = std::move(seat_of);
    game_set_look_hooks({game_take_look, settled, placed, cut});
}

void stop() {
    game_set_look_hooks({});
    g_seat_of = nullptr;
}

MoTechLookRotation late() {
    return binding::pads().look(0).late();
}
} // namespace dfs::look
