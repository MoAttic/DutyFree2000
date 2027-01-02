// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_events.h"
#include "client/in_public.h"
#include "client/snd_public.h"
#include "dfs_check.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <vector>

constexpr MoTechTickRate kFieldRate = {60000, 1001 * MOTECH_NS_PER_SECOND};

// Hands the queue of the Input plugin to the guest pads, as the engine does.
static void frame(const InputOptions &options, const binding::Assignment &devices,
                  const std::vector<PadSnapshot> &gamepads, bool use_mouse = true) {
    auto &input = host_input();
    auto &pads = binding::pads();
    pad_host_clear();
    if (pads.bind(options, devices))
        input.replay();
    for (size_t i = 0; i < gamepads.size(); ++i)
        input.gamepad(i, gamepads[i]);
    pads.begin_frame();
    const MoTechInputApi &api = input.api();
    MoTechInputEvent event{};
    while (api.poll(api.self, &event) == 1)
        pads.handle(event);
    MoTechSensorEvent reading{};
    while (api.poll_sensor(api.self, &reading) == 1)
        pads.sense(reading);
    pads.present_later(options, use_mouse);
    for (unsigned player = 0; player < devices.size(); ++player)
        pads.commit(player, kFieldRate);
    input.end_frame();
}

/** Tells whether an angle is what so many counts turn at a sensitivity of 100. */
static bool turned(int32_t units, double counts) {
    return std::abs(units * 360.0 / 4294967296.0 - counts * 0.022) < 1e-6;
}

static void host_input_reaches_the_guest_pads() {
    constexpr int space = 44, key_w = 26, key_a = 4, key_d = 7, key_l = 15;
    InputOptions options{};
    options.look_sensitivity = options.mouse_sensitivity = options.vertical_ratio = 100;
    options.move_deadzone = options.look_deadzone = 12;
    options.bindings[0][14][0] = InputOptions::default_binding;
    options.bindings[0][8][0] = InputOptions::default_binding;
    options.bindings[1][11][0] = binding::rt;
    binding::Assignment one(kNewSeats);
    one[0] = {true, true, 0};
    auto &input = host_input();
    PadSnapshot pad{};
    input.key(space, true);
    pad.buttons = 1u << binding::right_trigger;
    frame(options, one, {pad});
    assert(pad_held(0) == 0x4800);
    // A wheel click lasts one frame and a held key stays down without a new event.
    input.wheel(true);
    frame(options, one, {pad});
    assert(pad_held(0) == 0x4900);
    frame(options, one, {pad});
    assert(pad_held(0) == 0x4800);
    // Two opposite keys cancel out, and a key wins over the stick.
    input.key(space, false);
    input.key(key_w, true);
    input.key(key_a, true);
    pad = {};
    frame(options, one, {pad});
    assert(!pad_held(0) && pad_input(0).axes[2] == 0 && pad_input(0).axes[3] == 0);
    input.key(key_d, true);
    frame(options, one, {pad});
    assert(pad_input(0).axes[2] == 128);
    input.key(key_d, false);
    pad.axes = {32767, 0, 0, 0};
    frame(options, one, {pad});
    assert(pad_input(0).axes[2] == 0);
    input.release_all();
    pad.axes = {32767, -32768, 3000, 16384};
    frame(options, one, {pad});
    const auto sticks = pad_input(0);
    // The move stick sits in a corner, which the engine cuts back to the circle.
    assert(sticks.axes[2] == 217 && sticks.axes[3] == 37 && sticks.axes[0] == 128);
    assert(sticks.axes[1] > 175 && sticks.axes[1] < 190);
    options.stick_layout = 1;
    options.invert_look = 1;
    frame(options, one, {pad});
    assert(pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 255);
    options.stick_layout = 0;
    // The right stick pushed up reaches the guest as down, once.
    pad.axes = {0, 0, 0, -32768};
    frame(options, one, {pad});
    assert(pad_input(0).axes[1] == 255);
    // The gamepad setting leaves the mouse alone: moving down still looks down.
    frame(options, one, {PadSnapshot{}});
    input.motion(0, 400);
    frame(options, one, {PadSnapshot{}});
    assert(pad_input(0).axes[1] == 128 && pad_input(0).look.pitch < 0);
    binding::pads().release();
    frame(options, one, {PadSnapshot{}});
    options.invert_look = 0;
    pad.axes = {0, 0, 0, -32768};
    frame(options, one, {pad});
    assert(pad_input(0).axes[1] == 0);
    binding::pads().release();
    // The mouse turns the view in its own tick while the pad keeps its stick.
    pad.axes = {0, 0, 32767, 0};
    input.motion(-16, 32);
    frame(options, one, {pad});
    assert(pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 128);
    assert(turned(pad_input(0).look.yaw, 16) && turned(pad_input(0).look.pitch, -32));
    frame(options, one, {PadSnapshot{}});
    assert(pad_input(0).axes[0] == 128 && pad_input(0).look == LookTurn{});
    // Walking halves the move: while the key is held, or from one press to the next.
    pad.axes = {32767, 0, 0, 0};
    input.key(binding::walk, true);
    frame(options, one, {pad});
    assert(pad_input(0).axes[2] == 191);
    input.key(binding::walk, false);
    frame(options, one, {pad});
    assert(pad_input(0).axes[2] == 255);
    // What was held while the menu owned the devices stays silent until it is let go.
    pad = {};
    pad.buttons = 1u << binding::right_trigger;
    pad.axes = {32767, 0, 0, 0};
    input.key(space, true);
    input.mute({pad});
    binding::pads().release();
    frame(options, one, {pad});
    assert(!pad_held(0) && pad_input(0).axes[2] == 255);
    pad.buttons = 0;
    frame(options, one, {pad});
    pad.buttons = 1u << binding::right_trigger;
    frame(options, one, {pad});
    assert(pad_held(0) == 0x0800);
    // A second gamepad drives the second player only, and a held one survives a new assignment.
    binding::Assignment two(kNewSeats);
    two[0] = {true, true, 1};
    two[1] = {true, false, 0};
    frame(options, two, {pad, PadSnapshot{}});
    assert(!pad_held(0) && pad_input(0, 1).buttons == 0x0800 && pad_connected(1));
    input.key(key_l, true);
    frame(options, two, {pad, PadSnapshot{}});
    assert(pad_input(0).axes[0] == 255 && pad_input(0, 1).axes[0] == 128);
    input.mute({});
    binding::pads().release();
    pad_clear();
}

/** The options and devices of one player with a mouse at its default scale. */
static InputOptions mouse_options(binding::Assignment &devices) {
    InputOptions options{};
    options.look_sensitivity = options.mouse_sensitivity = options.vertical_ratio = 100;
    devices.assign(kNewSeats, {});
    devices[0] = {true, true, -1};
    pad_clear();
    host_input().release_all();
    binding::pads().release();
    return options;
}

/** The left mouse button fires, on R2, and the right one is the alternate fire, on R1. */
static void the_mouse_buttons_fire() {
    constexpr int left = 1, right = 3, r2 = 1 << 9, r1 = 1 << 11;
    binding::Assignment one(kNewSeats);
    InputOptions options = mouse_options(one);
    for (auto &action : options.bindings[0])
        action[0] = InputOptions::default_binding;
    auto &input = host_input();
    input.mouse_button(left, true);
    frame(options, one, {});
    assert(pad_held(0) == r2);
    input.mouse_button(right, true);
    frame(options, one, {});
    assert(pad_held(0) == (r2 | r1));
    input.mouse_button(left, false);
    frame(options, one, {});
    assert(pad_held(0) == r1);
    input.release_all();
    binding::pads().release();
    pad_clear();
}

/** A slow picture may run two ticks on the input of one frame. Only the first turns the view. */
static void a_frame_of_two_ticks_turns_once() {
    binding::Assignment one(kNewSeats);
    const InputOptions options = mouse_options(one);
    host_input().motion(10, 0);
    frame(options, one, {});
    assert(turned(pad_input(0).look.yaw, -10));
    binding::pads().commit(0, kFieldRate);
    assert(pad_input(0).look == LookTurn{});
}

static void a_free_mouse_turns_nothing() {
    binding::Assignment one(kNewSeats);
    const InputOptions options = mouse_options(one);
    host_input().motion(1000, -1000);
    frame(options, one, {}, false);
    assert(pad_input(0).look == LookTurn{} && pad_input(0).axes[0] == 128);
    frame(options, one, {});
    assert(pad_input(0).look == LookTurn{});
    // The menu owns the devices, so the guest reads no turn.
    host_input().motion(10, 0);
    frame(options, one, {});
    pad_host_suppress(true);
    assert(pad_input(0).look == LookTurn{});
    pad_host_suppress(false);
    binding::pads().release();
}

// ---- the gyro
constexpr uint32_t kFirstPad = 7, kSecondPad = 9;
constexpr uint64_t kReadingNs = 4'000'000;

/** Ten readings of a gyro that turns evenly, 40 ms in all. */
static void spin(uint32_t device, MoTechVec3 rate) {
    static uint64_t now = 1'000'000'000;
    for (int i = 0; i < 10; ++i) {
        now += kReadingNs;
        host_input().sensor({now, device, MOTECH_INPUT_GYRO, rate});
    }
}

/** Tells whether an angle is so many radians. */
static bool radians(int32_t units, double angle) {
    return std::abs(units * 2.0 * std::numbers::pi / 4294967296.0 - angle) < 1e-6;
}

/** The options and devices of one player with a gamepad whose gyro is always on. */
static InputOptions gyro_options(binding::Assignment &devices) {
    InputOptions options = mouse_options(devices);
    options.gyro_mode = MOTECH_GYRO_ALWAYS_ON;
    options.gyro_sensitivity = options.gyro_vertical_ratio = 100;
    options.bindings[1][kGyroAction][0] = InputOptions::default_binding;
    // No gamepad holds the seat for a frame, which forgets what an earlier case measured.
    frame(options, devices, {});
    devices[0] = {true, true, 0, kFirstPad};
    // The first reading of a gamepad has no time before it, so it only starts the clock.
    frame(options, devices, {PadSnapshot{}});
    spin(kFirstPad, {});
    frame(options, devices, {PadSnapshot{}});
    assert(pad_input(0).look == LookTurn{});
    return options;
}

/** The stick, the mouse and the gyro turn the view in one tick, and none takes from another. */
static void the_stick_and_the_gyro_turn_together() {
    binding::Assignment one(kNewSeats);
    InputOptions options = gyro_options(one);
    PadSnapshot pad{};
    pad.axes = {0, 0, 32767, -32768};
    spin(kFirstPad, {0.5f, 1, 0});
    frame(options, one, {pad});
    assert(pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 0);
    assert(radians(pad_input(0).look.yaw, 0.04) && radians(pad_input(0).look.pitch, 0.02));
    // A second tick of the same frame keeps the stick and turns by no reading twice.
    binding::pads().commit(0, kFieldRate);
    assert(pad_input(0).axes[0] == 255 && pad_input(0).look == LookTurn{});
    // The mouse adds to both.
    spin(kFirstPad, {0, 1, 0});
    host_input().motion(-100, 0);
    frame(options, one, {pad});
    const double counts = 100 * 0.022 * std::numbers::pi / 180.0;
    assert(pad_input(0).axes[0] == 255 && radians(pad_input(0).look.yaw, 0.04 + counts));
    pad_clear();
    binding::pads().release();
}

/** The scales and the two flips shape the turn, each axis by itself, and leave the stick alone. */
static void the_gyro_settings_shape_the_turn() {
    binding::Assignment one(kNewSeats);
    InputOptions options = gyro_options(one);
    const auto turn = [&] {
        spin(kFirstPad, {1, 1, 0});
        frame(options, one, {PadSnapshot{}});
        return pad_input(0).look;
    };
    options.gyro_sensitivity = 1000;
    options.gyro_vertical_ratio = 50;
    LookTurn look = turn();
    assert(radians(look.yaw, 0.4) && radians(look.pitch, 0.2));
    options.gyro_sensitivity = 25;
    options.gyro_vertical_ratio = 100;
    look = turn();
    assert(radians(look.yaw, 0.01) && radians(look.pitch, 0.01));
    options.gyro_sensitivity = 100;
    options.gyro_invert_x = 1;
    look = turn();
    assert(radians(look.yaw, -0.04) && radians(look.pitch, 0.04));
    options.gyro_invert_x = 0;
    options.gyro_invert_y = 1;
    look = turn();
    assert(radians(look.yaw, 0.04) && radians(look.pitch, -0.04));
    // The flips of the stick and of the mouse are settings of their own.
    options.gyro_invert_y = 0;
    options.invert_look = options.invert_y = 1;
    look = turn();
    assert(radians(look.pitch, 0.04) && pad_input(0).axes[1] == 128);
    pad_clear();
    binding::pads().release();
}

/** A gamepad that lies flat turns the view around the vertical of the room in Player space, and
 *  around its own up axis in Local space. */
static void the_space_picks_the_axis() {
    binding::Assignment one(kNewSeats);
    InputOptions options = gyro_options(one);
    host_input().sensor({1, kFirstPad, MOTECH_INPUT_ACCEL, {0, 0, 9.8f}});
    spin(kFirstPad, {0, 0, 1});
    frame(options, one, {PadSnapshot{}});
    assert(radians(pad_input(0).look.yaw, 0.04));
    options.gyro_space = MOTECH_GYRO_SPACE_LOCAL;
    spin(kFirstPad, {0, 0, 1});
    frame(options, one, {PadSnapshot{}});
    assert(radians(pad_input(0).look.yaw, 0));
    pad_clear();
    binding::pads().release();
}

/** Each mode listens to what it names: nothing, the aim of the guest or the Gyro button. */
static void the_mode_picks_when_the_gyro_turns() {
    binding::Assignment one(kNewSeats);
    InputOptions options = gyro_options(one);
    const auto turns = [&](int mode, bool button) {
        options.gyro_mode = mode;
        PadSnapshot pad{};
        pad.buttons = button ? 1u << (binding::Touchpad - binding::pad) : 0u;
        frame(options, one, {pad});
        spin(kFirstPad, {0, 1, 0});
        frame(options, one, {pad});
        assert(pad_held(0) == 0); // the guest has no such button
        return pad_input(0).look.yaw != 0;
    };
    assert(!turns(MOTECH_GYRO_OFF, false) && !turns(MOTECH_GYRO_OFF, true));
    assert(turns(MOTECH_GYRO_ALWAYS_ON, false) && turns(MOTECH_GYRO_ALWAYS_ON, true));
    assert(!turns(MOTECH_GYRO_HOLD_TO_ENABLE, false) && turns(MOTECH_GYRO_HOLD_TO_ENABLE, true));
    assert(turns(MOTECH_GYRO_HOLD_TO_PAUSE, false) && !turns(MOTECH_GYRO_HOLD_TO_PAUSE, true));
    assert(!turns(MOTECH_GYRO_WHILE_AIMING, false) && !turns(MOTECH_GYRO_WHILE_AIMING, true));
    binding::pads().look(0).settle({0, 0, 1, true});
    assert(turns(MOTECH_GYRO_WHILE_AIMING, false));
    binding::pads().look(0).settle({0, 0, 1, false});
    assert(!turns(MOTECH_GYRO_WHILE_AIMING, false));
    pad_clear();
    binding::pads().release();
}

/** Each gamepad turns the view of its own player. A reading outside of play, of an unknown gamepad
 *  or without a number turns none, and a new gamepad in a seat starts anew. */
static void readings_find_their_player() {
    binding::Assignment two(kNewSeats);
    const InputOptions options = gyro_options(two);
    two[1] = {true, false, 1, kSecondPad};
    const std::vector<PadSnapshot> pads(2);
    frame(options, two, pads);
    spin(kSecondPad, {});
    frame(options, two, pads);
    spin(kSecondPad, {0, 1, 0});
    spin(kSecondPad + 1, {0, 1, 0});
    host_input().sensor({1, kFirstPad, MOTECH_INPUT_GYRO, {NAN, 0, 0}});
    frame(options, two, pads);
    assert(pad_input(0).look == LookTurn{} && radians(pad_input(0, 1).look.yaw, 0.04));
    spin(kSecondPad, {0, 1, 0});
    frame(options, two, pads, false);
    assert(pad_input(0, 1).look == LookTurn{});
    frame(options, two, pads);
    assert(pad_input(0, 1).look == LookTurn{});
    two[1].sensor = kSecondPad + 1;
    spin(kSecondPad + 1, {0, 1, 0});
    frame(options, two, pads);
    assert(radians(pad_input(0, 1).look.yaw, 0.036)); // nine times lie between ten readings
    // The menu took the devices, so nothing that waited turns the view later.
    spin(kSecondPad + 1, {0, 1, 0});
    host_input().mute(pads);
    frame(options, two, pads);
    assert(pad_input(0, 1).look == LookTurn{});
    pad_clear();
    binding::pads().release();
}

/** The plugin is a full table of the sensor part, and passes the switch on to the host. */
static void the_plugin_offers_sensors() {
    const MoTechInputApi &api = host_input().api();
    MoTechPluginInfo info{};
    info.table = MOTECH_TABLE_HEADER(MoTechPluginInfo);
    info.kind = MOTECH_PLUGIN_INPUT;
    info.api_size = sizeof api;
    info.name = "test";
    info.api = &api;
    assert(motech_input_sensors(&info) == &api);
    assert(api.set_sensor_enabled(api.self, kFirstPad, true) == MOTECH_ERR_NOT_FOUND);
    host_input().sensor_switch([](uint32_t device, bool enabled) -> int {
        return device == kFirstPad && enabled ? MOTECH_OK : MOTECH_ERR_UNSUPPORTED;
    });
    assert(api.set_sensor_enabled(api.self, kFirstPad, true) == MOTECH_OK);
    assert(api.set_sensor_enabled(api.self, kSecondPad, true) == MOTECH_ERR_UNSUPPORTED);
    host_input().sensor_switch(nullptr);
}

// A console bind names a key as MoTech does, so the plugin has to report that code.
static void keys_have_console_names() {
    const struct {
        const char *name;
        int code;
    } keys[] = {{"a", 4},      {"z", 29},       {"1", 30},      {"9", 38},       {"0", 39},
                {"enter", 40}, {"escape", 41},  {"tab", 43},    {"space", 44},   {"/", 56},
                {"f1", 58},    {"f12", 69},     {"right", 79},  {"left", 80},    {"down", 81},
                {"up", 82},    {"mouse1", 513}, {"pad0", 1024}, {"pad14", 1038}, {"pad31", 1281}};
    for (const auto &key : keys) {
        MoTechInputSource named{};
        assert(motech_config_key_parse(key.name, &named) == MOTECH_OK);
        const auto ours = binding::source_of(key.code);
        assert(ours.device == named.device && ours.type == named.type && ours.code == named.code);
    }
    // No two keys share a code.
    std::vector<uint32_t> codes;
    for (int scancode = 1; scancode < 512; ++scancode)
        codes.push_back(binding::key_code(scancode));
    std::sort(codes.begin(), codes.end());
    assert(std::adjacent_find(codes.begin(), codes.end()) == codes.end());
}

// Plays a looping voice with a steady level of 2 * 256 on both channels, 256 after the headroom.
static void hold_a_tone() {
    sound_reset();
    audio_reset();
    uint8_t block[32]{4, 4};
    std::fill_n(block + 2, 14, 0x22);
    std::copy_n(block, 16, block + 16);
    block[17] = 3;
    sound_spu_write(0, block, sizeof block);
    sound_set_master(0, {0x3fff, 0x3fff});
    sound_voice_tone(0, 0) = {0x3fff, 0x3fff, 0x1000, 0x80ff, 0xdfe0, 0};
    sound_key_on(0, 1);
}

// The MoTech mixer reads its volumes from the cvars at every mix.
static void volumes_follow_the_cvars() {
    MoTechCvarRegistry *cvars = motech_cvar_registry_create();
    const MoTechAudioApi &api = audio_plugin(cvars);
    assert(motech_audio_api_complete(&api));
    hold_a_tone();
    const auto level = [&](const char *master, const char *music, const char *sfx) {
        assert(motech_cvar_set(cvars, MOTECH_CVAR_S_VOLUME, master) == MOTECH_OK);
        assert(motech_cvar_set(cvars, MOTECH_CVAR_S_MUSICVOLUME, music) == MOTECH_OK);
        assert(motech_cvar_set(cvars, MOTECH_CVAR_S_SFXVOLUME, sfx) == MOTECH_OK);
        // 1500 frames cross the end of the bus, so the voices must follow the cursor around it.
        std::vector<int16_t> out(1500 * 2);
        audio_render_frames(out.data(), 1500);
        for (int16_t s : out)
            assert(std::abs(s - out.back()) <= 1);
        return int(out.back());
    };
    audio_render_frames(nullptr, 100);
    const int full = level("1", "0", "1");
    assert(full > 250 && full <= 256);
    assert(std::abs(level("0.5", "1", "1") - full / 2) <= 1);
    assert(std::abs(level("1", "1", "0.25") - full / 4) <= 1);
    assert(level("0", "1", "1") == 0 && level("1", "1", "0") == 0);
    assert(level("1", "0", "1") == full);
    // The Sound switch silences the sound chip and keeps its volume.
    assert(motech_cvar_set(cvars, kSoundSwitchCvar, "0") == MOTECH_OK);
    assert(level("1", "0", "1") == 0);
    assert(motech_cvar_set(cvars, kSoundSwitchCvar, "1") == MOTECH_OK);
    assert(level("1", "0", "1") == full);
    audio_plugin(nullptr);
    motech_cvar_registry_destroy(cvars);
}

// A gameplay hold silences the sounds of the engine and keeps their place.
static void a_gameplay_hold_silences_engine_sounds() {
    const MoTechAudioApi &api = audio_plugin(nullptr);
    static int16_t samples[] = {1000, 1000, 1000, 1000};
    static const MoTechPcm pcm{samples, 4, 1, kAudioRateHz};
    const MoTechPlayDesc play{.pcm = &pcm,
                              .audio_class = MOTECH_AUDIO_SFX,
                              .gain = 1.0f,
                              .pan = 0.0f,
                              .loop = true,
                              .release_us = 0,
                              .priority = 0};
    assert(api.play_pcm(api.self, &play) > 0);
    std::array<int16_t, 8> out{};
    for (const bool held : {true, false}) {
        assert(api.set_gameplay_hold(api.self, held) == MOTECH_OK);
        assert(api.mix_frames(api.self, out.data(), 4) == 4);
        assert((out[0] == 0) == held);
    }
    audio_plugin(nullptr);
}

/** Every seat reads its own gamepad, for any number of seats, and a seat that goes lets go. */
static void every_seat_has_its_own_gamepad() {
    InputOptions options{};
    options.bindings[1][11][0] = binding::rt;
    for (const unsigned seats : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 17u}) {
        binding::Assignment all(seats);
        for (unsigned seat = 0; seat < seats; ++seat)
            all[seat] = {true, false, static_cast<int>(seat)};
        for (const unsigned held : {0u, seats / 2, seats - 1}) {
            std::vector<PadSnapshot> gamepads(seats);
            gamepads[held].buttons = 1u << binding::right_trigger;
            frame(options, all, gamepads);
            for (unsigned seat = 0; seat < seats; ++seat) {
                assert(pad_connected(seat));
                assert(pad_input(0, seat).buttons == (seat == held ? 0x0800 : 0));
            }
        }
        frame(options, binding::Assignment(1), {});
        assert(!pad_connected(seats - 1) && !pad_input(0, seats - 1).buttons);
        host_input().mute({});
        binding::pads().release();
        pad_clear();
    }
}

static int test_main() {
    pad_clear();
    assert(pad_script("3:2:start+lx=255") == 1);
    pad_host_button(14, true);
    assert(pad_held(2) == 0x4000 && pad_held(3) == 0x4008);
    assert(pad_input(4).axes[2] == 255 && pad_input(5).axes[2] == 128);
    pad_host_player(1, true);
    pad_host_axis(2, -1);
    assert(pad_input(3, 1).axes[2] == 0 && pad_input(3, 1).buttons == 0);
    pad_host_suppress(true);
    assert(!pad_held(3) && pad_input(3, 1).axes[2] == 128);
    pad_clear();
    assert(!pad_connected(1) && !pad_held(3));
    assert(binding::defaults(1, 14)[0] == binding::pad);

    host_input_reaches_the_guest_pads();
    every_seat_has_its_own_gamepad();
    the_mouse_buttons_fire();
    a_frame_of_two_ticks_turns_once();
    a_free_mouse_turns_nothing();
    the_stick_and_the_gyro_turn_together();
    the_gyro_settings_shape_the_turn();
    the_space_picks_the_axis();
    the_mode_picks_when_the_gyro_turns();
    readings_find_their_player();
    the_plugin_offers_sensors();
    keys_have_console_names();

    sound_reset();
    audio_reset();
    uint8_t block[16]{4, 1};
    std::fill_n(block + 2, 14, 0x22);
    sound_spu_write(0, block, sizeof block);
    sound_set_master(0, {0x3fff, 0x3fff});
    sound_voice_tone(0, 0) = {0x3fff, 0, 0x1000, 0x80ff, 0xdfe0, 0};
    sound_key_on(0, 1);
    sound_key_off(0, 1);
    sound_key_on(0, 1);
    assert(sound_voice(0, 0).key_on_seq == 2 && sound_voice(0, 0).key_off_seq == 1);
    assert(sound_voice(0, 0).active);
    int16_t stereo[64]{};
    audio_render_frames(stereo, 32);
    assert(stereo[2] > 200 && stereo[3] == 0);
    assert(!sound_voice(0, 0).active);
    audio_reset();
    audio_set_tick_ns(20000000);
    audio_tick();
    assert(audio_stats().frames == 960);

    assert(binding::axis_position(32767) == 1.0f && binding::axis_position(-32768) == -1.0f);
    assert(!binding::trigger_down(10157, false) && binding::trigger_down(10158, false));
    assert(binding::trigger_down(10157, true) && !binding::trigger_down(6000, true));

    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    int status = 0;
    cases.run("client", [&] { status = test_main(); });
    cases.run("gameplay_hold", a_gameplay_hold_silences_engine_sounds);
    // Many mixes of the whole engine do not fit the budget of a unit test.
    cases.run_heavy("volumes_follow_the_cvars", volumes_follow_the_cvars);
    return test_finish() != 0 ? 1 : status;
}
