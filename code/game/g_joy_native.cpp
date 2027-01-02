// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_joy_native.h"
extern "C" {
#include "g_util.h"
}
#include "g_demo.h"
#include "g_demo_native.h"
#include "g_public.h"
#include <bit>
#include <cstddef>

namespace {
/** Record offsets, sizes and limits of joy/joy.c. */
constexpr int kJoyControllerCount = 8;

/** The field of a controller record that joyTick clears, as the Decomp layout states it. */
constexpr uint32_t kClearedOffset = 0x154;

/** The random seed of every demo. */
constexpr uint32_t kDemoSeed = dfs::demo::kSeed;

/** The bytes that playback skips before the first record. */
constexpr uint32_t kDemoHeaderBytes = uint32_t(dfs::demo::kHeaderBytes);

static_assert(kClearedOffset == offsetof(JoyController, cleared));
} // namespace

/** Returns the number of controllers that are plugged in. */
void JoyUnit::joyNum() {
    result(joy_count(memory<JoyController>(globals.controllers, kJoyControllerCount)));
}

/** Returns the buttons a player holds. */
void JoyUnit::joyBut() {
    result(joy_buttons(controller()));
}

/** Returns the buttons a player pressed in this tick. */
void JoyUnit::joyNewBut() {
    result(controller()->pressed);
}

/** Returns the buttons a player let go in this tick. */
void JoyUnit::joyReleaseBut() {
    result(controller()->released);
}

/** Clears some buttons of a player. */
void JoyUnit::joyClearButs() {
    joy_clear(controller(), arg(1));
}

/** Clears the buttons of a player and centres its sticks. */
void JoyUnit::joyClearAll() {
    joy_clear_all(controller());
}

/** Sets the dead zone of the sticks of a player. */
void JoyUnit::joySetCentreZone() {
    controller()->centre = ctx->f[kFpArg0];
}

/** Sets the strength of the two rumble motors of a player. */
void JoyUnit::joySetShock() {
    joy_shock(controller(), static_cast<int32_t>(arg(1)), static_cast<int32_t>(arg(2)));
}

/** Returns the strength of the left rumble motor of a player. */
void JoyUnit::joyGetShockLeft() {
    result(controller()->left);
}

/** Returns the strength of the right rumble motor of a player. */
void JoyUnit::joyGetShockRight() {
    result(controller()->right);
}

/** Returns the buttons a player of this machine pressed in this tick. */
void JoyUnit::joyNewButLOCAL() {
    result(controller(true)->pressed);
}

/** Returns the buttons a player of this machine holds. */
void JoyUnit::joyButLOCAL() {
    result(joy_buttons(controller(true)));
}

/** Writes a value into a buffer and moves its cursor on. */
void JoyUnit::bufferAdd(uint32_t bits, unsigned width) {
    auto cursor = memory<uint32_t>(arg(0));
    joy_write(cursor, memory<uint8_t>(*cursor, width), bits, width);
}

/** Reads a value from a buffer and moves its cursor on. */
uint32_t JoyUnit::bufferRemove(unsigned width) {
    auto cursor = memory<uint32_t>(arg(0));
    return joy_read(cursor, memory<uint8_t>(*cursor, width), width);
}

/** Adds a byte to a buffer. */
void JoyUnit::BuffAddu8() {
    bufferAdd(arg(1), 1);
}

/** Adds a half word to a buffer. */
void JoyUnit::BuffAddu16() {
    bufferAdd(arg(1), 2);
}

/** Adds a word to a buffer. */
void JoyUnit::BuffAddu32() {
    bufferAdd(arg(1), kWordBytes);
}

/** Adds a float to a buffer. */
void JoyUnit::BuffAddfloat() {
    bufferAdd(std::bit_cast<uint32_t>(ctx->f[kFpArg0]), kWordBytes);
}

/** Takes a byte from a buffer. */
void JoyUnit::BuffRemoveu8() {
    result(bufferRemove(1));
}

/** Takes a half word from a buffer. */
void JoyUnit::BuffRemoveu16() {
    result(bufferRemove(2));
}

/** Takes a word from a buffer. */
void JoyUnit::BuffRemoveu32() {
    result(bufferRemove(kWordBytes));
}

/** Takes a float from a buffer. */
void JoyUnit::BuffRemovefloat() {
    ctx->f[0] = std::bit_cast<float>(bufferRemove(kWordBytes));
}

/** The record of the controller that drives a player. The number of a local player counts the
 *  players of this machine alone. */
JoyController *player_controller(const GuestCall &call, uint32_t player, bool local) {
    if (!local) {
        player = joy_player(player, call.sword(call.globals.level),
                            call.sword(call.globals.local_count));
    }
    const uint32_t index = call.word(call.globals.playercontrollers + player * kWordBytes);
    return call.memory<JoyController>(call.globals.controllers +
                                      index * static_cast<uint32_t>(sizeof(JoyController)));
}

/** The controller of the player that the call names. */
JoyController *JoyUnit::controller(bool local) const {
    return player_controller(*this, arg(0), local);
}

/** Starts the playback of a demo with the seed of every demo, or ends it. The host records from
 *  here on when it was asked for. */
void JoyUnit::replayReset() {
    const uint32_t mode = arg(0);
    slot(globals.replaymode) = mode;
    if (mode == kReplayPlay) {
        slot(globals.replaybuflen) = arg(kArg3);
        slot(globals.replayptr) = arg(2) + kDemoHeaderBytes;
        slot(globals.replaynumplayers) = arg(1);
        slot(globals.replaybuf) = arg(2);
        slot(globals.replayend) = 0;
        util_newrndseed(memory<uint64_t>(globals.seed), memory<uint32_t>(globals.count), kDemoSeed);
    }
    if (mode == kReplayOff) {
        demo_begin_level(*this);
    }
}

/** The guest plays the record of a tick, and the view turns by its look word. */
void JoyUnit::replayTick() {
    if (word(globals.replaymode) == kReplayPlay) {
        game_look_replay(demo_next_look(*this));
    }
    runBody();
}

/** Polls the controllers as the game does, then records what the tick read. */
void JoyUnit::joyTick() {
    nestedCall(globals.joyMtapTick, 0, {});
    slot(globals.joy_justdisconnected) = 0;
    for (uint32_t i = 0; i < kJoyControllerCount; ++i) {
        const uint32_t pad = globals.controllers + i * static_cast<uint32_t>(sizeof(JoyController));
        slot(pad + kClearedOffset) = 0;
        nestedCall(globals.controllerTick, 0, {pad});
    }
    // The first American release scans for no cheats.
    if (!globals.earlyUS) {
        nestedCall(globals.cheatTick, 0, {});
    }
    nestedCall(globals.replayTick, 0, {});
    demo_record_tick(*this);
}
