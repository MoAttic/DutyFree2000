// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the view of a player. The guest turns its view by a stick in playerTick, which reads
// a byte with a dead zone. The host adds the turn of the mouse to the same two angles right before
// that, so the guest still holds its own limits, moves, aims and draws with the turned view. The
// record follows PlayerRecord of the TimeSplitters decompilation (player_layout.h), whose start is
// the same in all three editions: turn[0] is the heading and turn[2] the pitch, in degrees. Its
// word aiming is not zero while the player aims with the crosshair, in both aim modes of the game.
#include "g_native.h"
#include "g_public.h"
#include <cmath>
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

/** The guest controller that drives the player of a record. */
uint32_t Call::playerController(uint32_t player) {
    const uint32_t entry =
        joy_player(word(player), sword(globals.level), sword(globals.local_count));
    return word(globals.playercontrollers + entry * kWordBytes);
}

/** The view of a player as the host hears it. */
GameView Call::playerView(uint32_t player) {
    // The guest zooms by the field of view, and an override of it scales both.
    return {playerController(player), *memory<float>(player + kPlayerHeading),
            *memory<float>(player + kPlayerPitch),
            *memory<float>(player + kPlayerFov) /
                dfs_viewFov(static_cast<float>(kNormalFovDegrees)),
            word(player + kPlayerAiming) != 0};
}

/** Turns the view of a player by what its mouse did since the last player tick. */
void Call::turnView(uint32_t player) {
    GameLookTurn turn;
    if (const auto demo = std::exchange(g_demo_turn, std::nullopt)) {
        turn = *demo;
    } else if (g_look_hooks.take && !game_demo_replaying(ram)) {
        turn = g_look_hooks.take(playerController(player));
    }
    if (word(player + kPlayerMoveState) == kMovedByGuest) {
        return;
    }
    if (turn.yaw != 0) {
        *memory<float>(player + kPlayerHeading) +=
            static_cast<float>(static_cast<double>(turn.yaw) * kDegreesPerUnit);
    }
    if (turn.pitch != 0) {
        *memory<float>(player + kPlayerPitch) +=
            static_cast<float>(static_cast<double>(turn.pitch) * kDegreesPerUnit);
        slot(player + kPlayerTurnMode) = kPitchByHand;
    }
}

/** Runs the player tick of the guest with the view turned by the mouse, then tells the host where
 *  the view ended up. */
void Call::playerTick() {
    const uint32_t player = viewPlayer();
    if (player) {
        turnView(player);
    }
    runBody();
    if (player && g_look_hooks.settled) {
        g_look_hooks.settled(playerView(player));
    }
}

/** Places a player at a start, which every spawn and every teleport of the guest goes through. */
void Call::playerSetStartPos() {
    const uint32_t player = arg(0);
    runBody();
    if (g_look_hooks.placed) {
        g_look_hooks.placed(playerView(player));
    }
}

/** Sets the camera mode. A change is a cut to a scene, a death camera or back. */
void Call::camSetMode() {
    uint32_t &mode = slot(globals.camera);
    const bool changed = mode != arg(0);
    mode = arg(0);
    if (changed && g_look_hooks.cut) {
        g_look_hooks.cut();
    }
}
