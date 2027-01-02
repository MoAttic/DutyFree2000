// SPDX-License-Identifier: GPL-3.0-or-later
// The view of a player. The guest turns its view by a stick in playerTick, which reads a byte with
// a dead zone. The host adds the turn of the mouse to the same two angles right before that, so the
// guest still holds its own limits, moves, aims and draws with the turned view. The record follows
// PlayerRecord of the TimeSplitters decompilation (player_layout.h), whose start is the same in all
// three editions: turn[0] is the heading and turn[2] the pitch, in degrees. Its word aiming is not
// zero while the player aims with the crosshair, in both aim modes of the game.
#include "g_look.h"
extern "C" {
#include "g_joy.h"
#include "g_math.h"
}
#include "g_cam_native.h"
#include "g_joy_input.h"
#include "g_public.h"
#include "sys/sys_interp.h"
#include <numbers>
#include <optional>
#include <utility>

namespace {
constexpr uint32_t kPlayerHeading = 0x114, kPlayerPitch = 0x11c, kPlayerTurnMode = 0x120,
                   kPlayerMoveState = 0x128, kPlayerAiming = 0x320;
/** The turn mode in which the guest leaves the pitch to the player. In the others it may bring the
 *  view back to level while the player walks. */
constexpr uint32_t kPitchByHand = 1;
/** The move state in which the guest walks the player to a turret and turns the view itself. */
constexpr uint32_t kMovedByGuest = 6;
/** The field of view of a player without a scope, in degrees. */
constexpr int kNormalFovDegrees = 60;
/** The camera modes that look from the eyes of the player (camTick of cam.c). */
constexpr uint32_t kOwnEyes = 0, kOwnEyesAgain = 7;
/** The radians of one unit of a turn. */
constexpr double kRadiansPerUnit = 2.0 * std::numbers::pi / 4294967296.0;
/** The degrees of one unit of a turn, which is 1/2^32 of a full turn. */
constexpr double kDegreesPerUnit = 360.0 / 4294967296.0;
/** A recorded turn keeps the upper half of each angle, the yaw in the high half of its word. */
constexpr unsigned kRecordShift = 16;
constexpr uint32_t kRecordMask = 0xffff;

GameLookHooks g_look_hooks;
/** The turn a demo gives the next player tick, while one records or plays. */
std::optional<GameLookTurn> g_demo_turn;
/** What a recording could not write yet, less than one step of it. */
GameLookTurn g_demo_rest;

/** Adds two angles, which wrap at a full turn. */
int32_t add_angles(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b));
}

/** Splits an angle into what a record holds and the rest, which is never negative. */
std::pair<uint32_t, int32_t> split(int32_t angle) {
    const auto bits = static_cast<uint32_t>(angle);
    return {bits >> kRecordShift, static_cast<int32_t>(bits & kRecordMask)};
}

/** The guest controller that drives the player of a record. */
uint32_t controller_of(const GuestCall &call, uint32_t player) {
    const GuestSymbols &at = call.globals;
    const uint32_t entry =
        joy_player(call.word(player), call.sword(at.level), call.sword(at.local_count));
    return call.word(at.playercontrollers + entry * kWordBytes);
}

/** The view of a player as the host hears it. */
GameView view_of(const GuestCall &call, uint32_t player) {
    // The guest zooms by the field of view, and an override of it scales both.
    const float normal = dfs_viewFov(static_cast<float>(kNormalFovDegrees));
    return {.controller = controller_of(call, player),
            .heading = *call.memory<float>(player + kPlayerHeading),
            .pitch = *call.memory<float>(player + kPlayerPitch),
            .zoom = *call.memory<float>(player + kPlayerFov) / normal,
            .aiming = call.word(player + kPlayerAiming) != 0};
}

/** The turn of the next player tick: the one of a demo first, else what the mouse did. */
GameLookTurn next_turn(const GuestCall &call, uint32_t player) {
    if (const auto demo = std::exchange(g_demo_turn, std::nullopt)) {
        return *demo;
    }
    if (g_look_hooks.take && !game_demo_replaying(call.ram)) {
        return g_look_hooks.take(controller_of(call, player));
    }
    return {};
}
} // namespace

void game_set_look_hooks(const GameLookHooks &hooks) {
    g_look_hooks = hooks;
    g_demo_turn.reset();
    g_demo_rest = {};
}

uint32_t game_look_record(uint32_t controller) {
    const GameLookTurn live = g_look_hooks.take ? g_look_hooks.take(controller) : GameLookTurn{};
    const auto [yaw, yaw_rest] = split(add_angles(live.yaw, g_demo_rest.yaw));
    const auto [pitch, pitch_rest] = split(add_angles(live.pitch, g_demo_rest.pitch));
    g_demo_rest = {yaw_rest, pitch_rest};
    const uint32_t record = (yaw << kRecordShift) | pitch;
    game_look_replay(record);
    return record;
}

void game_look_replay(uint32_t record) {
    g_demo_turn = GameLookTurn{static_cast<int32_t>(record & ~kRecordMask),
                               static_cast<int32_t>(record << kRecordShift)};
}

void look_turn(GuestCall &call, uint32_t player) {
    const GameLookTurn turn = next_turn(call, player);
    if (call.word(player + kPlayerMoveState) == kMovedByGuest) {
        return;
    }
    if (turn.yaw != 0) {
        *call.memory<float>(player + kPlayerHeading) +=
            static_cast<float>(static_cast<double>(turn.yaw) * kDegreesPerUnit);
    }
    if (turn.pitch != 0) {
        *call.memory<float>(player + kPlayerPitch) +=
            static_cast<float>(static_cast<double>(turn.pitch) * kDegreesPerUnit);
        call.slot(player + kPlayerTurnMode) = kPitchByHand;
    }
    if (game_pad_player(controller_of(call, player)) == 0) {
        dfs::sys::live_camera().turn({turn.yaw * kRadiansPerUnit, turn.pitch * kRadiansPerUnit});
    }
}

bool look_leads(const GuestCall &call, uint32_t player) {
    const uint32_t mode = call.word(call.globals.camera);
    const bool own_eyes = mode == kOwnEyes || mode == kOwnEyesAgain;
    const bool own_turn = call.word(player + kPlayerMoveState) != kMovedByGuest;
    const bool first = game_pad_player(controller_of(call, player)) == 0;
    const bool live = first && !game_demo_replaying(call.ram);
    return own_eyes && own_turn && live;
}

void look_settled(const GuestCall &call, uint32_t player) {
    if (g_look_hooks.settled) {
        g_look_hooks.settled(view_of(call, player));
    }
}

void look_placed(const GuestCall &call, uint32_t player) {
    if (g_look_hooks.placed) {
        g_look_hooks.placed(view_of(call, player));
    }
}

void look_cut() {
    if (g_look_hooks.cut) {
        g_look_hooks.cut();
    }
}
