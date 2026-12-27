// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_events.h"
#include "client/in_public.h"
#include "client/snd_public.h"
#include "dfs_check.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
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
    pads.present_later(options, use_mouse);
    for (unsigned player = 0; player < kInputPlayers; ++player)
        pads.commit(player, kFieldRate);
    input.end_frame();
}

static void host_input_reaches_the_guest_pads() {
    constexpr int space = 44, key_w = 26, key_a = 4, key_d = 7, key_l = 15;
    InputOptions options{};
    options.look_sensitivity = options.mouse_sensitivity = options.vertical_ratio = 100;
    options.move_deadzone = options.look_deadzone = 12;
    options.bindings[0][14][0] = InputOptions::default_binding;
    options.bindings[0][8][0] = InputOptions::default_binding;
    options.bindings[1][11][0] = binding::rt;
    binding::Assignment one{};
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
    // The gamepad setting leaves the mouse alone: moving down still reaches the guest as down.
    frame(options, one, {PadSnapshot{}});
    input.motion(0, 400);
    frame(options, one, {PadSnapshot{}});
    assert(pad_input(0).axes[1] == 255);
    binding::pads().release();
    frame(options, one, {PadSnapshot{}});
    options.invert_look = 0;
    pad.axes = {0, 0, 0, -32768};
    frame(options, one, {pad});
    assert(pad_input(0).axes[1] == 0);
    binding::pads().release();
    input.motion(-16, 32);
    frame(options, one, {PadSnapshot{}});
    assert(pad_input(0).axes[0] == 81 && pad_input(0).axes[1] == 186);
    // What no level has turned yet reaches the guest on the next tick.
    frame(options, one, {PadSnapshot{}});
    assert(pad_input(0).axes[0] == 90 && pad_input(0).axes[1] == 128);
    frame(options, one, {PadSnapshot{}});
    assert(pad_input(0).axes[0] == 128 && pad_input(0).axes[1] == 128);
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
    binding::Assignment two{};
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
    devices = {};
    devices[0] = {true, true, -1};
    pad_clear();
    host_input().release_all();
    binding::pads().release();
    return options;
}

/** The degrees the guest turns in one NTSC tick at a right stick byte, as the profile says. */
static double guest_turn(uint8_t byte) {
    const MoTechStickProfile profile = binding::look_stick_profile({60000, 1001000000000ull});
    const double travel = std::abs(byte - 128) / static_cast<double>(profile.axis_steps);
    const double used =
        (travel - profile.inner_deadzone) / (profile.outer_cap - profile.inner_deadzone);
    const double full = profile.max_degrees_per_second * 1001.0 / 60000.0;
    const double turn = full * std::pow(std::clamp(used, 0.0, 1.0), profile.curve_exponent);
    return byte < 128 ? -turn : turn;
}

static void one_count_moves_past_the_dead_zone() {
    binding::Assignment one{};
    const InputOptions options = mouse_options(one);
    for (const float count : {1.0f, -1.0f}) {
        host_input().motion(count, 0);
        frame(options, one, {});
        assert(guest_turn(pad_input(0).axes[0]) * double{count} > 0 && pad_input(0).axes[1] == 128);
        frame(options, one, {});
        assert(pad_input(0).axes[0] == 128);
    }
    // Parts of a count add up, so none is cut.
    for (int part = 0; part < 4; ++part) {
        host_input().motion(0.25f, 0);
        frame(options, one, {});
    }
    assert(pad_input(0).axes[0] > 128);
}

/** The degrees the guest turns in one second of a mouse that reports at rate_hz. */
static double turned_in_a_second(int rate_hz) {
    constexpr int ticks = 60, counts = 720;
    binding::Assignment one{};
    const InputOptions options = mouse_options(one);
    double turned = 0;
    for (int tick = 0, report = 0; tick < ticks; ++tick) {
        for (; report < (tick + 1) * rate_hz / ticks; ++report) {
            host_input().motion(static_cast<float>(counts) / static_cast<float>(rate_hz), 0);
        }
        frame(options, one, {});
        turned += guest_turn(pad_input(0).axes[0]);
    }
    return turned;
}

static void yaw_is_linear_at_every_report_rate() {
    binding::Assignment one{};
    const double asked = 720 * binding::mouse_scale(mouse_options(one)).x_degrees_per_count;
    for (const int rate_hz : {60, 144}) {
        assert(std::abs(turned_in_a_second(rate_hz) - asked) < 0.05);
    }
}

static void a_free_mouse_leaves_the_stick_at_rest() {
    binding::Assignment one{};
    const InputOptions options = mouse_options(one);
    // A flick leaves a turn waiting, which must not survive the release of the mouse.
    host_input().motion(1000, -1000);
    frame(options, one, {});
    assert(pad_input(0).axes[0] == 255 && pad_input(0).axes[1] == 1);
    frame(options, one, {}, false);
    assert(pad_input(0).axes[0] == 128 && pad_input(0).axes[1] == 128);
    frame(options, one, {});
    assert(pad_input(0).axes[0] == 128 && pad_input(0).axes[1] == 128);
    binding::pads().release();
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
    constexpr SoundCommand queue[] = {{1, 0x0980, 0x3fff}, {1, 0x0a80, 0x3fff}, {1, 0x0000, 0x3fff},
                                      {1, 0x0100, 0x3fff}, {1, 0x0200, 0x1000}, {1, 0x0300, 0x8000},
                                      {1, 0x0400, 0xc020}, {2, 0x1500, 1}};
    for (const auto &entry : queue)
        sound_command(entry.type, entry.reg, entry.value);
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
    const MoTechPlayDesc play{&pcm, MOTECH_AUDIO_SFX, 1.0f, 0.0f, true};
    assert(api.play_pcm(api.self, &play) > 0);
    std::array<int16_t, 8> out{};
    for (const bool held : {true, false}) {
        assert(api.set_gameplay_hold(api.self, held) == MOTECH_OK);
        assert(api.mix_frames(api.self, out.data(), 4) == 4);
        assert((out[0] == 0) == held);
    }
    audio_plugin(nullptr);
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
    one_count_moves_past_the_dead_zone();
    yaw_is_linear_at_every_report_rate();
    a_free_mouse_leaves_the_stick_at_rest();
    keys_have_console_names();

    sound_reset();
    audio_reset();
    uint8_t block[16]{4, 1};
    std::fill_n(block + 2, 14, 0x22);
    sound_spu_write(0, block, sizeof block);
    constexpr SoundCommand queue[] = {{1, 0x0980, 0x3fff}, {1, 0x0a80, 0x3fff}, {1, 0x0000, 0x3fff},
                                      {1, 0x0200, 0x1000}, {1, 0x0300, 0x8000}, {1, 0x0400, 0xc020},
                                      {2, 0x1500, 1},      {2, 0x1600, 1},      {2, 0x1500, 1}};
    sound_batch(std::size(queue), [&](uint32_t index, SoundCommand &entry) {
        entry = queue[index];
        return true;
    });
    assert(sound_voice(0, 0).key_on_seq == 2 && sound_voice(0, 0).key_off_seq == 1);
    assert(sound_voice_keys(0) == 1);
    int16_t stereo[64]{};
    audio_render_frames(stereo, 32);
    assert(stereo[2] > 200 && stereo[3] == 0);
    assert(!sound_voice_keys(0) && sound_voice_endx(0) == 1);
    audio_reset();
    audio_set_vblank_ns(20000000);
    audio_vblank();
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
