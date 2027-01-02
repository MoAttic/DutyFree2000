// SPDX-License-Identifier: GPL-3.0-or-later
// The controllers of the guest. The simulation gives the pads of a step to g_joy_input, and the
// records of the guest take them from there. The demos of joy.c are here too.
#include "g_joy_native.h"
#include "g_demo.h"
#include "g_demo_native.h"
#include "g_joy_input.h"
#include "g_public.h"
#include "sys/sys_ps2_float.h"
#include <bit>

extern "C" {
#include "g_util.h"
}

namespace {
/** The bytes that playback skips before the first record. */
constexpr uint32_t kDemoHeaderBytes = uint32_t(dfs::demo::kHeaderBytes);
/** The buttons of player one that end a demo. */
constexpr uint32_t kDemoStopButtons = 0x950;
/** What a tick after the last record counts as: one frame and no update. */
constexpr uint32_t kRestTickFrames = 1;

/** A multitap is looked for once in this many ticks, the one of the second port halfway. */
constexpr uint32_t kSlotPollTicks = 120, kSecondPortTick = kSlotPollTicks / 2;
constexpr uint32_t kPadPorts = 2;

/** What the pad library reports for a pad that is ready, and the id of a DualShock 2. */
constexpr int32_t kPadStable = 6, kDualShockId = 0x79;
/** The order of the motors: the small one, the large one and four that no pad has. */
constexpr uint8_t kMotorOrder[JoyAlignBytes] = {0, 1, 0xff, 0xff, 0xff, 0xff};
/** The pad axis behind each axis of the guest record. */
constexpr unsigned kPadAxis[JoyAxisCount] = {2, 0, 3, 1};
/** The controllers of a port follow each other. */
constexpr int32_t kSlotsOfPort = 4;

/** The record axis behind each stick axis that the game asks for. An odd one points up. */
constexpr unsigned kStickAxis[JoyAxisCount] = {0, 2, 1, 3};
/** The byte of a stick at rest, and the scales of both halves of its range. */
constexpr int32_t kStickRest = 128;
constexpr float kLowerHalfScale = 0.0078125f, kUpperHalfSteps = 127.0f;

/** The presses that count for a button code, and the buttons that one keeps. */
constexpr uint32_t kCodePresses = 0xf0f0, kCodeButtons = 0xf0ff;
constexpr uint32_t kCodes = 6;
/** The flags of the last three button codes. */
constexpr uint32_t kFourthCodeFlag = 3, kFifthCodeFlag = 4, kLastCodeFlag = kCodes - 1;
/** The sounds of a flag that goes on and off. */
constexpr uint32_t kSoundOn = 140, kSoundOff = 142;

/** The buttons of a pad in the two bytes that the console reads, the first one high. */
uint32_t guest_buttons(uint16_t buttons) {
    constexpr unsigned kByteBits = 8;
    constexpr uint32_t kByteMask = 0xff;
    return ((buttons & kByteMask) << kByteBits) | (buttons >> kByteBits);
}

/** Turns a stick byte into -1 to 1 without its dead zone, with the bits of the PS2 float unit. */
uint32_t stick_value(int32_t raw, float centre) {
    const uint32_t zone = std::bit_cast<uint32_t>(centre), one = std::bit_cast<uint32_t>(1.0f);
    const uint32_t steps = ps2fp::itof(static_cast<uint32_t>(raw - kStickRest), 0);
    const uint32_t place = raw < kStickRest
                               ? ps2fp::mul(steps, std::bit_cast<uint32_t>(kLowerHalfScale))
                               : ps2fp::div(steps, std::bit_cast<uint32_t>(kUpperHalfSteps));
    if (!ps2fp::less(0, zone)) {
        return place;
    }
    if (ps2fp::less(place, zone ^ ps2fp::kSign)) {
        return ps2fp::div(ps2fp::add(place, zone), ps2fp::sub(one, zone));
    }
    if (ps2fp::less(zone, place)) {
        return ps2fp::div(ps2fp::sub(place, zone), ps2fp::sub(one, zone));
    }
    return 0;
}

/** One stick axis of a controller, positive to the right and up. An axis that no stick has is at
 *  rest. */
float stick_axis(const JoyController &pad, uint32_t axis) {
    if (axis >= JoyAxisCount) {
        return 0.0f;
    }
    const uint32_t value = stick_value(pad.axes[kStickAxis[axis]], pad.centre);
    return std::bit_cast<float>(axis % 2 != 0 ? value ^ ps2fp::kSign : value);
}

/** The record of a controller by its number. The ones of remote players follow the eight of this
 *  machine. */
JoyController *numbered_controller(const GuestCall &call, uint32_t number) {
    return call.memory<JoyController>(call.globals.controllers +
                                      number * static_cast<uint32_t>(sizeof(JoyController)));
}

/** Takes the sticks and the buttons of a pad into the record of its controller. */
void take_input(JoyController &pad, const GamePad &input) {
    pad.buttons = guest_buttons(input.buttons);
    for (unsigned i = 0; i < JoyAxisCount; ++i) {
        pad.axes[i] = input.axes[kPadAxis[i]];
    }
    pad.id = kDualShockId;
    pad.id_before = kDualShockId;
}
} // namespace

/** Opens every controller at the start of the program. */
void JoyUnit::joyMake() {
    JoyController *const pads = ports();
    for (int i = 0; i < JoyPortCount; ++i) {
        joy_open(&pads[i]);
    }
    for (uint32_t port = 0; port < kPadPorts; ++port) {
        slot(globals.max_slots + port * kWordBytes) = game_pad_slots(port);
    }
}

/** Opens one controller. */
void JoyUnit::controllerOpen() {
    joy_open(memory<JoyController>(arg(0)));
}

/** Polls the controllers, looks for button codes and plays a demo, then records what the tick
 *  read. */
void JoyUnit::joyTick() {
    joyMtapTick();
    slot(globals.joy_justdisconnected) = 0;
    JoyController *const pads = ports();
    for (int i = 0; i < JoyPortCount; ++i) {
        pads[i].cleared = 0;
        tickController(pads[i]);
    }
    // The first American release scans for no button codes.
    if (!globals.earlyUS) {
        cheatTick();
    }
    replayTick();
    demo_record_tick(*this);
}

/** Looks for a multitap on each port now and then. */
void JoyUnit::joyMtapTick() {
    uint32_t &ticks = slot(globals.mtappollcount);
    if (ticks == 0) {
        slot(globals.max_slots) = game_pad_slots(0);
    } else if (ticks == kSecondPortTick) {
        slot(globals.max_slots + kWordBytes) = game_pad_slots(1);
    }
    ticks = (ticks + 1) % kSlotPollTicks;
}

/** Steps one controller. */
void JoyUnit::controllerTick() {
    tickController(*memory<JoyController>(arg(0)));
}

void JoyUnit::tickController(JoyController &pad) {
    const auto place = static_cast<uint32_t>(pad.port * kSlotsOfPort + pad.slot);
    const unsigned player = game_pad_player(place);
    const bool offered =
        pad.slot <= sword(globals.max_slots + static_cast<uint32_t>(pad.port) * kWordBytes);
    const bool plugged = offered && player < kGuestPlayers && g_pad_seats[player].pad.connected;
    pad.type_before = pad.type;
    pad.type = plugged ? kPadStable : 0;
    if (!plugged) {
        if (pad.type_before != 0) {
            slot(globals.joy_justdisconnected) = 1;
        }
        pad.state = JoyStateAbsent;
    } else if (pad.state == JoyStateAbsent) {
        pad.state = JoyStateMotors;
    } else if (pad.state == JoyStateMotors) {
        std::memcpy(pad.align, kMotorOrder, sizeof pad.align);
        pad.state = JoyStateReady;
    }
    if (pad.state != JoyStateReady) {
        return joy_release(&pad);
    }
    pad.held_before = pad.buttons;
    take_input(pad, g_pad_seats[player].pad);
    joy_drive_motors(&pad);
    game_rumble(player, pad.right, pad.left);
    pad.pressed = pad.buttons & ~pad.held_before;
    pad.released = pad.held_before & ~pad.buttons;
    if (pad.pressed & kCodePresses) {
        notePress(pad.buttons);
    }
}

void JoyUnit::notePress(uint32_t buttons) {
    uint32_t &next = slot(globals.cycbufpos);
    memory<uint16_t>(globals.cycbuf, JoyCodeButtons)[next] =
        static_cast<uint16_t>(buttons & kCodeButtons);
    next = (next + 1) % JoyCodeButtons;
}

/** Runs each button code that the newest presses are, and then forgets them. */
void JoyUnit::cheatTick() {
    const auto *codes = memory<JoyCode>(globals.cheats, kCodes);
    auto *history = memory<uint16_t>(globals.cycbuf, JoyCodeButtons);
    for (uint32_t i = 0; i < kCodes; ++i) {
        if (joy_code_entered(&codes[i], history, word(globals.cycbufpos))) {
            if (i == 0) {
                cheat1();
            } else {
                flipFlag(i);
            }
            std::memset(history, 0, JoyCodeButtons * sizeof *history);
        }
    }
}

void JoyUnit::flipFlag(uint32_t number) {
    uint8_t &flag = *memory<uint8_t>(globals.pcarray + number);
    flag = static_cast<uint8_t>(1 - flag);
    soundFlag(flag != 0);
}

void JoyUnit::soundFlag(bool on) {
    nestedCall(globals.soundStart, 0, {on ? kSoundOn : kSoundOff, 0});
}

/** Flips a flag of the table by its number. */
void JoyUnit::setCheat() {
    flipFlag(arg(0));
}

/** Flips the flag of the first button code, which stands beside the table. */
void JoyUnit::cheat1() {
    uint32_t &flag = slot(globals.val1);
    flag = 1 - flag;
    soundFlag(flag != 0);
}

/** Flips flag 1, for the second button code. */
void JoyUnit::setcheat1() {
    flipFlag(1);
}

/** Flips flag 2, for the third button code. */
void JoyUnit::setcheat2() {
    flipFlag(2);
}

/** Flips flag 3, for the fourth button code. */
void JoyUnit::setcheat3() {
    flipFlag(kFourthCodeFlag);
}

/** Flips flag 4, for the fifth button code. */
void JoyUnit::setcheat4() {
    flipFlag(kFifthCodeFlag);
}

/** Flips flag 5, for the last button code. */
void JoyUnit::setcheat5() {
    flipFlag(kLastCodeFlag);
}

/** Returns the number of controllers that are plugged in. */
void JoyUnit::joyNum() {
    result(joy_count(ports()));
}

/** Gives the ready controllers to the local players and returns their number. */
void JoyUnit::joyUpdatePorts() {
    result(joy_map_ports(ports(), memory<uint32_t>(globals.playercontrollers, JoyMappedPorts)));
}

/** Returns the pads that a port took when the game last looked. */
void JoyUnit::joyMtapGetSlots() {
    result(word(globals.max_slots + arg(0) * kWordBytes));
}

/** Returns a stick byte as -1 to 1 without its dead zone. */
void JoyUnit::joyFixVal() {
    ctx->f[0] = std::bit_cast<float>(stick_value(sarg(0), ctx->f[kFpArg0]));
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

/** Returns a stick axis of a player. */
void JoyUnit::joyGetAxis() {
    ctx->f[0] = stick_axis(*controller(), arg(1));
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

/** Returns a stick axis of a player of this machine. */
void JoyUnit::joyGetAxisLOCAL() {
    ctx->f[0] = stick_axis(*controller(true), arg(1));
}

void JoyUnit::bufferAdd(uint32_t &cursor, uint32_t bits, unsigned width) {
    joy_write(&cursor, memory<uint8_t>(cursor, width), bits, width);
}

uint32_t JoyUnit::bufferRemove(uint32_t &cursor, unsigned width) {
    return joy_read(&cursor, memory<uint8_t>(cursor, width), width);
}

/** Adds a byte to a buffer. */
void JoyUnit::BuffAddu8() {
    bufferAdd(slot(arg(0)), arg(1), 1);
}

/** Adds a half word to a buffer. */
void JoyUnit::BuffAddu16() {
    bufferAdd(slot(arg(0)), arg(1), 2);
}

/** Adds a word to a buffer. */
void JoyUnit::BuffAddu32() {
    bufferAdd(slot(arg(0)), arg(1), kWordBytes);
}

/** Adds a float to a buffer. */
void JoyUnit::BuffAddfloat() {
    bufferAdd(slot(arg(0)), std::bit_cast<uint32_t>(ctx->f[kFpArg0]), kWordBytes);
}

/** Takes a byte from a buffer. */
void JoyUnit::BuffRemoveu8() {
    result(bufferRemove(slot(arg(0)), 1));
}

/** Takes a half word from a buffer. */
void JoyUnit::BuffRemoveu16() {
    result(bufferRemove(slot(arg(0)), 2));
}

/** Takes a word from a buffer. */
void JoyUnit::BuffRemoveu32() {
    result(bufferRemove(slot(arg(0)), kWordBytes));
}

/** Takes a float from a buffer. */
void JoyUnit::BuffRemovefloat() {
    ctx->f[0] = std::bit_cast<float>(bufferRemove(slot(arg(0)), kWordBytes));
}

/** Writes the controller of a player into a packet of the link. */
void JoyUnit::putControllerInBuff() {
    const JoyController &pad = *numbered_controller(*this, linkController());
    uint32_t at = arg(1);
    for (const uint32_t buttons : {pad.buttons, pad.cleared, pad.pressed, pad.released}) {
        bufferAdd(at, buttons, 2);
    }
    for (const int32_t axis : pad.axes) {
        bufferAdd(at, static_cast<uint32_t>(axis), 1);
    }
    bufferAdd(at, std::bit_cast<uint32_t>(pad.centre), kWordBytes);
}

/** Reads the controller of a player from a packet of the link. */
void JoyUnit::getControllerFromBuff() {
    JoyController &pad = *numbered_controller(*this, linkController());
    uint32_t at = arg(1);
    for (uint32_t *buttons : {&pad.buttons, &pad.cleared, &pad.pressed, &pad.released}) {
        *buttons = bufferRemove(at, 2);
    }
    for (int32_t &axis : pad.axes) {
        axis = static_cast<int32_t>(bufferRemove(at, 1));
    }
    pad.centre = std::bit_cast<float>(bufferRemove(at, kWordBytes));
}

/** Returns the number of the controller that drives a player. */
void JoyUnit::getControllerNumber() {
    result(linkController());
}

uint32_t JoyUnit::linkController() const {
    return word(globals.playercontrollers +
                joy_entry(arg(0), sword(globals.local_count)) * kWordBytes);
}

JoyController *JoyUnit::ports() const {
    return memory<JoyController>(globals.controllers, JoyPortCount);
}

JoyController *player_controller(const GuestCall &call, uint32_t player, bool local) {
    if (!local) {
        player = joy_player(player, call.sword(call.globals.level),
                            call.sword(call.globals.local_count));
    }
    return numbered_controller(call,
                               call.word(call.globals.playercontrollers + player * kWordBytes));
}

JoyController *JoyUnit::controller(bool local) const {
    return player_controller(*this, arg(0), local);
}

void JoyUnit::replayReset() {
    const uint32_t mode = arg(0);
    slot(globals.replaymode) = mode;
    if (mode == kReplayPlay) {
        slot(globals.replaybuflen) = arg(kArg3);
        slot(globals.replayptr) = arg(2) + kDemoHeaderBytes;
        slot(globals.replaynumplayers) = arg(1);
        slot(globals.replaybuf) = arg(2);
        slot(globals.replayend) = 0;
        util_newrndseed(memory<uint64_t>(globals.seed), memory<uint32_t>(globals.count),
                        dfs::demo::kSeed);
    }
    if (mode == kReplayOff) {
        demo_begin_level(*this);
    }
}

bool JoyUnit::playRecord(JoyController &pad) {
    uint32_t &at = slot(globals.replayptr);
    const uint32_t ticks = bufferRemove(at, 1);
    slot(globals.tickframesi) = ticks;
    *memory<float>(globals.tickframesf) = static_cast<float>(ticks);
    const uint32_t updates = bufferRemove(at, 1);
    slot(globals.updateframesi) = updates;
    *memory<float>(globals.updateframesf) = static_cast<float>(updates);
    slot(globals.gameframe) = bufferRemove(at, kWordBytes);
    for (uint32_t *buttons : {&pad.held_before, &pad.buttons, &pad.pressed, &pad.released}) {
        *buttons = bufferRemove(at, 2);
    }
    for (int32_t &axis : pad.axes) {
        axis = static_cast<int32_t>(bufferRemove(at, 1));
    }
    const uint32_t seed = bufferRemove(at, kWordBytes);
    (void)bufferRemove(at, kWordBytes); // the look word, which the view took already
    return seed == static_cast<uint32_t>(*memory<uint64_t>(globals.seed));
}

void JoyUnit::replayTick() {
    if (word(globals.replaymode) != kReplayPlay) {
        return;
    }
    game_look_replay(demo_next_look(*this));
    uint32_t &ended = slot(globals.replayend);
    const uint32_t held = joy_buttons(player_controller(*this, 0, false));
    bool end = ended == 0 && (held & kDemoStopButtons) != 0;
    const uint32_t players = word(globals.replaynumplayers);
    for (uint32_t i = 0; i < players; ++i) {
        JoyController &pad = *player_controller(*this, i, true);
        const bool left =
            word(globals.replayptr) < word(globals.replaybuf) + word(globals.replaybuflen);
        if (ended == 0 && left) {
            end = !playRecord(pad) || end;
        } else {
            end = true;
            slot(globals.tickframesi) = kRestTickFrames;
            *memory<float>(globals.tickframesf) = static_cast<float>(kRestTickFrames);
            slot(globals.updateframesi) = 0;
            *memory<float>(globals.updateframesf) = 0.0f;
            pad.held_before = 0;
            joy_release(&pad);
        }
        if (end && ended == 0) {
            ended = 1;
            DemoUnit{{ram, ctx, runtime, globals}}.demoEnd();
        }
    }
}
