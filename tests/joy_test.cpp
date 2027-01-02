// SPDX-License-Identifier: GPL-3.0-or-later
// The controllers of a made up guest in all three editions: plugging in, the multitap, the rumble,
// the button codes, the sticks, the packets of the link and the playback of a demo.
#include "dfs_check.h"
#include "g_joy_input.h"
#include "guest_symbols.h"
#include "native_vectors.h"
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

namespace {
constexpr uint32_t kRecord = 384, kPort = 256, kSlot = 260, kType = 264, kState = 272,
                   kHeldBefore = 284, kButtons = 288, kPressed = 292, kReleased = 296, kAxes = 300,
                   kCentre = 316, kRight = 320, kLeft = 321, kCleared = 340;
constexpr uint32_t kCodeBytes = 48, kCodeLength = 40;
/** Buttons as the host names them, and as the guest record holds them. */
constexpr uint16_t kCross = 0x4000, kTriangle = 0x1000, kStart = 0x8;
constexpr uint32_t kGuestCross = 0x40, kGuestTriangle = 0x10, kGuestStart = 0x800;
constexpr uint32_t kBuffer = 0x500001;

struct Motors {
    unsigned player;
    uint8_t small, large;
    bool operator==(const Motors &) const = default;
};
std::vector<Motors> g_motors;
std::vector<uint32_t> g_sounds;

struct JoyVectors : NativeVectors {
    const GuestSymbols &at;

    explicit JoyVectors(unsigned i) : NativeVectors(i), at(kGuestSymbols[i]) {
        g_ps2RecompiledFunctionTable[(at.soundStart - g_ps2RecompiledFunctionTableBase) / 4] =
            [](uint8_t *, R5900Context *ctx, PS2Runtime *) {
                g_sounds.push_back(getRegU32(ctx, 4));
                ctx->pc = getRegU32(ctx, 31);
            };
        game_set_rumble([](unsigned player, uint8_t small, uint8_t large) {
            g_motors.push_back({player, small, large});
        });
    }

    int64_t call(uint32_t GuestSymbols::*function, Return kind = None,
                 std::initializer_list<uint32_t> args = {},
                 std::initializer_list<float> floats = {}) {
        const uint32_t target[] = {kGuestSymbols[0].*function, kGuestSymbols[1].*function,
                                   kGuestSymbols[2].*function};
        return run(target, kind, args, floats);
    }
    float value(uint32_t GuestSymbols::*function, std::initializer_list<uint32_t> args,
                std::initializer_list<float> floats = {}) {
        return std::bit_cast<float>(static_cast<uint32_t>(call(function, Float, args, floats)));
    }
    uint32_t pad(uint32_t number, uint32_t field) const {
        return at.controllers + number * kRecord + field;
    }
    uint32_t read(uint32_t number, uint32_t field) {
        return word_at(pad(number, field));
    }
    void tick(unsigned count = 1) {
        for (unsigned i = 0; i < count; ++i) {
            call(&GuestSymbols::joyTick);
        }
    }

    /** A program at its start: every controller names its place, and no button code is short. */
    void start() {
        std::fill_n(ram.begin() + at.controllers, 16 * kRecord, uint8_t{0});
        for (uint32_t i = 0; i < 16; ++i) {
            word(pad(i, kPort), i % 8 / 4);
            word(pad(i, kSlot), i % 4);
        }
        for (uint32_t i = 0; i < 6; ++i) {
            word(at.cheats + i * kCodeBytes, 0xffffffff);
            word(at.cheats + i * kCodeBytes + kCodeLength, 2);
        }
        for (unsigned player = 0; player < kGuestPlayers; ++player) {
            game_feed_pad(player, {});
        }
        word(at.level, 1);
        word(at.local_count, 1);
        word(at.mtappollcount, 0);
        for (uint32_t i = 0; i < 8; ++i) {
            word(at.playercontrollers + i * 4, i);
        }
        call(&GuestSymbols::joyMake);
        g_motors.clear();
        g_sounds.clear();
    }

    /** A pad that is plugged in is read on its second tick, and one that is pulled out rests. */
    void a_pad_comes_and_goes() {
        start();
        CHECK(read(0, kCentre) == bits(0.25f));
        const GamePad held{.connected = true, .buttons = kCross | kStart, .axes = {1, 2, 3, 4}};
        game_feed_pad(0, held);
        tick();
        CHECK(read(0, kState) == 70 && read(0, kType) == 6 && read(0, kButtons) == 0);
        CHECK(read(0, kAxes) == 128 && call(&GuestSymbols::joyNum, Integer) == 0);
        tick();
        CHECK(read(0, kState) == 99 && read(0, kButtons) == (kGuestCross | kGuestStart));
        CHECK(read(0, kPressed) == (kGuestCross | kGuestStart) && read(0, kReleased) == 0);
        CHECK(read(0, kAxes) == 3 && read(0, kAxes + 4) == 1);
        CHECK(read(0, kAxes + 8) == 4 && read(0, kAxes + 12) == 2);
        CHECK(call(&GuestSymbols::joyNum, Integer) == 1);
        word(pad(0, kCleared), 0xffff);
        tick();
        CHECK(read(0, kPressed) == 0 && read(0, kCleared) == 0);
        game_feed_pad(0, {.connected = true});
        tick();
        CHECK(read(0, kReleased) == (kGuestCross | kGuestStart) && read(0, kButtons) == 0);
        CHECK(word_at(at.joy_justdisconnected) == 0);
        game_feed_pad(0, {});
        tick();
        CHECK(read(0, kState) == 0 && word_at(at.joy_justdisconnected) == 1);
        tick();
        CHECK(word_at(at.joy_justdisconnected) == 0);
    }

    /** The third player brings a multitap, so the first port takes four pads. */
    void a_multitap_holds_four() {
        start();
        for (unsigned player = 0; player < kGuestPlayers; ++player) {
            game_feed_pad(player, {.connected = true});
        }
        call(&GuestSymbols::joyMake);
        CHECK(call(&GuestSymbols::joyMtapGetSlots, Integer, {0}) == 4);
        CHECK(call(&GuestSymbols::joyMtapGetSlots, Integer, {1}) == 1);
        tick(2);
        CHECK(call(&GuestSymbols::joyUpdatePorts, Integer) == 4);
        CHECK(word_at(at.playercontrollers + 12) == 3 && read(4, kState) == 0);
        // Without the last two players the second pad moves to the second port.
        game_feed_pad(2, {});
        game_feed_pad(3, {});
        tick(2);
        CHECK(call(&GuestSymbols::joyUpdatePorts, Integer) == 2);
        CHECK(word_at(at.playercontrollers + 4) == 4);
        // The game looks for the multitap once in 120 ticks.
        CHECK(call(&GuestSymbols::joyMtapGetSlots, Integer, {0}) == 4);
        word(at.mtappollcount, 119);
        tick();
        CHECK(call(&GuestSymbols::joyMtapGetSlots, Integer, {0}) == 4);
        tick();
        CHECK(call(&GuestSymbols::joyMtapGetSlots, Integer, {0}) == 1);
    }

    /** The motors get the two strengths, whose top bit flips in every tick. */
    void the_motors_run() {
        start();
        game_feed_pad(1, {.connected = true});
        tick(2);
        CHECK((g_motors == std::vector<Motors>{{1, 0, 0}}));
        word(at.local_count, 2);
        word(at.playercontrollers + 4, 4);
        call(&GuestSymbols::joySetShock, None, {1, 50, 1});
        g_motors.clear();
        tick(2);
        CHECK((g_motors == std::vector<Motors>{{1, 129, 178}, {1, 1, 50}}));
        CHECK(ram[pad(4, kRight)] == 1 && ram[pad(4, kLeft)] == 50);
    }

    /** A button code flips its flag once and forgets the presses. */
    void a_button_code_flips_a_flag() {
        start();
        const uint32_t code = at.cheats + 2 * kCodeBytes;
        word(code, kGuestTriangle << 16 | kGuestCross);
        for (const uint16_t buttons : {uint16_t{0}, kCross, uint16_t{0}, kTriangle}) {
            game_feed_pad(0, {.connected = true, .buttons = buttons});
            tick(2);
        }
        if (at.earlyUS) { // this edition has the codes and never looks for them
            CHECK(g_sounds.empty());
            call(&GuestSymbols::cheatTick);
        }
        CHECK(ram[at.pcarray + 2] == 1 && g_sounds == std::vector<uint32_t>{140});
        call(&GuestSymbols::cheatTick);
        CHECK(g_sounds.size() == 1);
        call(&GuestSymbols::setcheat2);
        CHECK(ram[at.pcarray + 2] == 0 && g_sounds.back() == 142);
        call(&GuestSymbols::cheat1);
        CHECK(word_at(at.val1) == 1 && g_sounds.back() == 140);
        call(&GuestSymbols::setCheat, None, {5});
        CHECK(ram[at.pcarray + 5] == 1);
        call(&GuestSymbols::setcheat5);
        CHECK(ram[at.pcarray + 5] == 0 && g_sounds.size() == 5);
        ram[at.pcarray + 2] = 0;
        word(at.val1, 0);
    }

    /** The sticks reach from -1 to 1 outside of their dead zone. */
    void the_sticks_have_a_dead_zone() {
        start();
        const auto fix = [&](uint32_t raw, float zone) {
            return value(&GuestSymbols::joyFixVal, {raw}, {zone});
        };
        CHECK(fix(0, 0) == -1 && fix(255, 0) == 1 && fix(96, 0) == -0.25f && fix(128, 0) == 0);
        CHECK(fix(0, 0.25f) == -1 && fix(255, 0.25f) == 1);
        CHECK(fix(97, 0.25f) == 0 && fix(128, 0.25f) == 0 && fix(159, 0.25f) == 0);
        CHECK(std::abs(fix(192, 0.25f) - (64.0f / 127.0f - 0.25f) / 0.75f) < 1e-6f);
        const uint32_t raw[] = {255, 0, 0, 255};
        for (uint32_t i = 0; i < 4; ++i) {
            word(pad(0, kAxes) + i * 4, raw[i]);
        }
        const float seen[] = {1, 1, -1, -1, 0};
        for (uint32_t axis = 0; axis < 5; ++axis) {
            CHECK(value(&GuestSymbols::joyGetAxis, {0, axis}) == seen[axis]);
            CHECK(value(&GuestSymbols::joyGetAxisLOCAL, {0, axis}) == seen[axis]);
        }
    }

    /** A packet of the link holds the controller of a remote player in 16 bytes. */
    void a_packet_holds_a_controller() {
        start();
        word(at.local_count, 2);
        word(at.playercontrollers + 5 * 4, 9);
        CHECK(call(&GuestSymbols::getControllerNumber, Integer, {3}) == 9);
        CHECK(call(&GuestSymbols::getControllerNumber, Integer, {1}) == 1);
        word(pad(9, kButtons), 0x1234);
        word(pad(9, kCleared), 0x5678);
        word(pad(9, kPressed), 0x9abc);
        word(pad(9, kReleased), 0xdef0);
        for (uint32_t i = 0; i < 4; ++i) {
            word(pad(9, kAxes) + i * 4, 10 + i);
        }
        put(pad(9, kCentre), {0.5f});
        const std::vector<uint8_t> before(ram.begin() + pad(9, 0), ram.begin() + pad(10, 0));
        ram[kBuffer + 16] = 0x55;
        call(&GuestSymbols::putControllerInBuff, None, {3, kBuffer});
        constexpr std::array<uint8_t, 12> packed = {0x34, 0x12, 0x78, 0x56, 0xbc, 0x9a,
                                                    0xf0, 0xde, 10,   11,   12,   13};
        CHECK(std::equal(packed.begin(), packed.end(), ram.begin() + kBuffer));
        CHECK(ram[kBuffer + 16] == 0x55);
        for (uint32_t field = kButtons; field < kRight; field += 4) {
            word(pad(9, field), 0);
        }
        word(pad(9, kCleared), 0);
        call(&GuestSymbols::getControllerFromBuff, None, {3, kBuffer});
        CHECK(std::equal(before.begin(), before.end(), ram.begin() + pad(9, 0)));
    }

    /** Puts a demo of one record into memory and starts it. */
    void load_demo(uint32_t seed) {
        constexpr uint32_t kDemo = 0x600000;
        const std::array<uint8_t, 18> input = {2, 1,  7, 0,  0, 0,  0x10, 0,  0x20,
                                               0, 48, 0, 64, 0, 11, 12,   13, 14};
        std::copy(input.begin(), input.end(), ram.begin() + kDemo + 112);
        std::memcpy(&ram[kDemo + 112 + input.size()], &seed, sizeof seed);
        call(&GuestSymbols::replayReset, None, {1, 1, kDemo, 112 + 26});
        word(at.gamestate, 0);
    }

    /** A demo plays its records and ends behind the last one, on a wrong seed and on Start. */
    void a_demo_plays_and_ends() {
        start();
        load_demo(2);
        call(&GuestSymbols::replayTick);
        CHECK(word_at(at.tickframesi) == 2 && word_at(at.tickframesf) == bits(2.0f));
        CHECK(word_at(at.updateframesi) == 1 && word_at(at.updateframesf) == bits(1.0f));
        CHECK(word_at(at.gameframe) == 7 && read(0, kHeldBefore) == 0x10);
        CHECK(read(0, kButtons) == 0x20 && read(0, kPressed) == 48 && read(0, kReleased) == 64);
        CHECK(read(0, kAxes) == 11 && read(0, kAxes + 12) == 14);
        CHECK(word_at(at.replayend) == 0 && word_at(at.gamestate) == 0);
        call(&GuestSymbols::replayTick);
        CHECK(word_at(at.replayend) == 1 && word_at(at.gamestate) == 5);
        CHECK(read(0, kButtons) == 0 && read(0, kHeldBefore) == 0 && read(0, kAxes) == 128);
        CHECK(word_at(at.tickframesi) == 1 && word_at(at.updateframesf) == 0);
        load_demo(3);
        call(&GuestSymbols::replayTick);
        CHECK(word_at(at.gamestate) == 5 && read(0, kButtons) == 0x20);
        load_demo(2);
        word(pad(0, kButtons), kGuestStart);
        call(&GuestSymbols::replayTick);
        CHECK(word_at(at.gamestate) == 5);
        word(at.replaymode, 0);
        word(at.gamestate, 0);
        call(&GuestSymbols::replayTick);
        CHECK(word_at(at.gamestate) == 0);
    }

    /** A turn of the view waits for a player tick, and no longer than a few fields. */
    void a_turn_waits_for_its_player() {
        start();
        const GamePad turned{.connected = true, .look = {100, -7}};
        const auto took = [](uint32_t controller, int32_t yaw, int32_t pitch) {
            const GameLookTurn turn = game_take_look(controller);
            return turn.yaw == yaw && turn.pitch == pitch;
        };
        (void)game_take_look(0); // the cases before took no turn, so the seats are old
        (void)game_take_look(4);
        game_feed_pad(0, turned);
        game_feed_pad(0, turned);
        game_feed_pad(1, turned);
        CHECK(took(0, 200, -14) && took(0, 0, 0));
        CHECK(game_pad_player(4) == 1 && game_pad_player(1) == kGuestPlayers &&
              game_pad_player(8) == kGuestPlayers);
        CHECK(took(4, 100, -7) && took(1, 0, 0));
        game_feed_pad(0, turned);
        game_drop_looks();
        CHECK(took(0, 0, 0));
        game_feed_pad(0, turned);
        for (int field = 0; field < 9; ++field) {
            game_feed_pad(0, {.connected = true});
        }
        CHECK(took(0, 0, 0));
    }

    void vectors() {
        a_pad_comes_and_goes();
        a_multitap_holds_four();
        the_motors_run();
        a_button_code_flips_a_flag();
        the_sticks_have_a_dead_zone();
        a_packet_holds_a_controller();
        a_demo_plays_and_ends();
        a_turn_waits_for_its_player();
    }
};
} // namespace

int main(int argc, char **argv) {
    test_begin();
    const int status = runVectors<JoyVectors>(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
