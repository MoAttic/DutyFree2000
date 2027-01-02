// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_look.h"
#include "client/in_events.h"
#include "client/in_public.h"
#include "g_joy_input.h"
#include "g_public.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace dfs::look {
namespace {
constexpr double kRadiansPerDegree = std::numbers::pi / 180.0;
/** The radians of one unit of a turn that waits for the guest. */
constexpr double kRadiansPerUnit = 2.0 * std::numbers::pi / 4294967296.0;
/** The cell of a view matrix that holds the height of the back axis of its camera. */
constexpr int kBackHeight = sys::kMatrixSide + 2;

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

void late(uint64_t tick, const sys::PicturePlace &place, float (&view)[sys::kMatrixFloats]) {
    const auto missing = sys::live_camera().turn_after(tick, place.alpha);
    if (!missing) {
        return;
    }
    binding::Pads &pads = binding::pads();
    const MoTechLookAngles ahead = pads.look_ahead(0, host_input().motion_waiting(), place.share);
    const GameLookTurn &waiting = g_pad_seats[0].waiting;
    const double yaw = missing->yaw + waiting.yaw * kRadiansPerUnit + ahead.yaw;
    const double pitch = missing->pitch + waiting.pitch * kRadiansPerUnit + ahead.pitch;
    const double turned = std::hypot(yaw, pitch);
    if (turned == 0.0) {
        return;
    }
    const double most =
        kLateLimitDegrees * kRadiansPerDegree * static_cast<double>(pads.look(0).zoom());
    const double held = std::min(1.0, most / turned);
    MoTechLook from{}, to{};
    from.pitch = -std::asin(std::clamp(static_cast<double>(view[kBackHeight]), -1.0, 1.0));
    to.yaw = yaw * held;
    to.pitch = from.pitch + pitch * held;
    MoTechLookRotation rotation{};
    if (motech_look_rotation(&from, &to, &rotation) != MOTECH_OK) {
        throw std::logic_error("MoTech refused the turn of a late picture");
    }
    sys::turn_view(rotation.m, view);
}
} // namespace dfs::look
