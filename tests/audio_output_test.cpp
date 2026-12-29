// SPDX-License-Identifier: GPL-3.0-or-later
// The output backend of the desktop against a faked SDL: the listed devices, open, mute, a change
// of the buffer mode, speakers and spatial audio while sound plays, a lost device, the refused
// configs, and the MoTech output stage that the mix passes. No sound system, thread or wait.
#include "dfs_check.h"
#include "sys/sys_audio_output.h"
#include "sys/sys_internal.h"
#include "sys/sys_public.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
/** One device of the faked system. */
struct FakeDevice {
    SDL_AudioDeviceID id;
    const char *name;
    int channels;
};

/** The whole faked sound system and what was asked of it. */
struct FakeSdl {
    std::vector<FakeDevice> devices{{11, "Speakers", 2}, {12, "Speakers", 6}, {13, "", 2}};
    bool window = false;
    int audio_refs = 0;
    int opens = 0;
    int refuse_opens = 0;
    bool refuse_system = false;
    bool refuse_resume = false;
    bool live = false;
    SDL_AudioDeviceID asked = 0;
    SDL_AudioSpec spec{};
    std::string block;
    SDL_AudioStreamCallback callback = nullptr;
    void *user = nullptr;
    std::vector<int16_t> heard;
};
FakeSdl g_sdl;
int g_stream_tag = 0;
int g_pulls = 0;

/** Hands the device a steady level and counts the pull. */
void pull(int16_t *out, size_t frames) {
    std::fill_n(out, frames * 2, int16_t{1000});
    ++g_pulls;
}

/** Lets the faked device ask for some bytes, as its thread would. */
void device_asks(int bytes) {
    g_sdl.heard.clear();
    g_pulls = 0;
    assert(g_sdl.live);
    g_sdl.callback(g_sdl.user, reinterpret_cast<SDL_AudioStream *>(&g_stream_tag), bytes, bytes);
}

void devices_changed(SDL_EventType type, SDL_AudioDeviceID which) {
    SDL_Event event{};
    event.type = type;
    event.adevice.which = which;
    dfs::sys::audio_event(event);
}
} // namespace

SDL_InitFlags SDL_WasInit(SDL_InitFlags) {
    return (g_sdl.window ? SDL_INIT_VIDEO : 0) | (g_sdl.audio_refs > 0 ? SDL_INIT_AUDIO : 0);
}
bool SDL_InitSubSystem(SDL_InitFlags) {
    if (g_sdl.refuse_system) {
        return false;
    }
    ++g_sdl.audio_refs;
    return true;
}
void SDL_QuitSubSystem(SDL_InitFlags) {
    --g_sdl.audio_refs;
}
bool SDL_GetAudioDeviceFormat(SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *) {
    spec->channels = 2;
    for (const FakeDevice &device : g_sdl.devices)
        if (device.id == id)
            spec->channels = device.channels;
    return true;
}
SDL_AudioDeviceID *SDL_GetAudioPlaybackDevices(int *count) {
    *count = int(g_sdl.devices.size());
    auto *ids = static_cast<SDL_AudioDeviceID *>(
        std::malloc(g_sdl.devices.size() * sizeof(SDL_AudioDeviceID)));
    assert(ids != nullptr);
    for (size_t i = 0; i < g_sdl.devices.size(); ++i)
        ids[i] = g_sdl.devices[i].id;
    return ids;
}
const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID id) {
    for (const FakeDevice &device : g_sdl.devices)
        if (device.id == id)
            return device.name;
    return nullptr;
}
void SDL_free(void *memory) {
    std::free(memory);
}
bool SDL_SetHint(const char *, const char *value) {
    g_sdl.block = value;
    return true;
}
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback callback, void *user) {
    if (g_sdl.refuse_opens > 0) {
        --g_sdl.refuse_opens;
        return nullptr;
    }
    ++g_sdl.opens;
    g_sdl.live = true;
    g_sdl.asked = id;
    g_sdl.spec = *spec;
    g_sdl.callback = callback;
    g_sdl.user = user;
    return reinterpret_cast<SDL_AudioStream *>(&g_stream_tag);
}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *) {
    return !g_sdl.refuse_resume;
}
void SDL_DestroyAudioStream(SDL_AudioStream *) {
    g_sdl.live = false;
}
bool SDL_PutAudioStreamData(SDL_AudioStream *, const void *data, int bytes) {
    const auto *samples = static_cast<const int16_t *>(data);
    g_sdl.heard.insert(g_sdl.heard.end(), samples, samples + bytes / 2);
    return true;
}

namespace {
/** Which layout the stage takes, and which configs a device of so many channels refuses. */
void layouts_follow_the_config() {
    using dfs::sys::audio_config_status;
    using dfs::sys::audio_stage_layout;
    MoTechAudioOutputConfig config{"default", MOTECH_SPEAKERS_AUTO, false,
                                   MOTECH_AUDIO_LATENCY_BALANCED};
    assert(audio_stage_layout(config, 8) == MOTECH_SPEAKERS_STEREO);
    config.spatial = true;
    assert(audio_stage_layout(config, 2) == MOTECH_SPEAKERS_HEADPHONES);
    assert(audio_stage_layout(config, 6) == MOTECH_SPEAKERS_SURROUND51);
    assert(audio_stage_layout(config, 8) == MOTECH_SPEAKERS_SURROUND71);
    assert(audio_config_status(config, 4) == MOTECH_ERR_UNSUPPORTED);
    config.speakers = MOTECH_SPEAKERS_STEREO;
    assert(audio_stage_layout(config, 8) == MOTECH_SPEAKERS_HEADPHONES);
    config.speakers = MOTECH_SPEAKERS_SURROUND71;
    assert(audio_config_status(config, 8) == MOTECH_OK);
    assert(audio_config_status(config, 6) == MOTECH_ERR_UNSUPPORTED);
}

/** The highest sample that the limiter lets through. */
constexpr int kCeiling = 31655;

/** A mix at the ceiling that the crossfeed lifts past full scale comes out under the ceiling, and
 *  its wave keeps its shape instead of being cut flat. */
void headphones_never_cut_a_loud_mix() {
    constexpr int frames = 4096, period = 480, half = period / 2;
    static std::array<int16_t, frames * 2> in{}, shaped{};
    for (int f = 0; f < frames; ++f) {
        const int at = f % period < half ? f % period : period - f % period;
        const auto value = static_cast<int16_t>((at * 2 - half) * kCeiling / half);
        in[size_t(f) * 2] = in[size_t(f) * 2 + 1] = value;
    }
    static dfs::sys::AudioStage stage;
    assert(stage.open(MOTECH_SPEAKERS_HEADPHONES, 48000));
    assert(stage.apply(in.data(), shaped.data(), frames));
    int peak = 0, flat = 0, longest_flat = 0;
    for (int f = 1; f < frames; ++f) {
        const int now = shaped[size_t(f) * 2], before = shaped[size_t(f) * 2 - 2];
        peak = std::max(peak, std::abs(now));
        // The first period holds the attack, so the shape is judged after it.
        flat = f > period && now == before ? flat + 1 : 0;
        longest_flat = std::max(longest_flat, flat);
    }
    assert(peak == kCeiling && longest_flat <= 4);
    assert(!stage.open(MOTECH_SPEAKERS_STEREO, 4000) && stage.channels() == 0);
}

/** The stage passes stereo on to the bit, crosses the head on headphones and spreads over 5.1. */
void stage_shapes_the_mix() {
    constexpr size_t frames = 2048;
    static std::array<int16_t, frames * 2> in{};
    static std::array<int16_t, frames * 8> shaped{};
    for (size_t i = 0; i < in.size(); ++i) {
        in[i] = static_cast<int16_t>(i % 2 == 0 ? static_cast<int>(i) - kCeiling : kCeiling);
    }
    static dfs::sys::AudioStage stage;
    assert(stage.open(MOTECH_SPEAKERS_STEREO, 48000) && stage.channels() == 2);
    assert(stage.apply(in.data(), shaped.data(), frames));
    assert(std::memcmp(in.data(), shaped.data(), sizeof(in)) == 0);

    // A click on the left alone reaches the right ear 1/3000 of a second later.
    in = {};
    in[0] = 10000;
    assert(stage.open(MOTECH_SPEAKERS_HEADPHONES, 48000) && stage.channels() == 2);
    assert(stage.apply(in.data(), shaped.data(), frames));
    assert(shaped[0] > 0 && shaped[1] == 0 && shaped[15 * 2 + 1] == 0 && shaped[16 * 2 + 1] > 0);

    assert(stage.open(MOTECH_SPEAKERS_SURROUND51, 48000) && stage.channels() == 6);
    assert(stage.apply(in.data(), shaped.data(), frames));
    assert(shaped[0] == 10000 && shaped[1] == 0 && shaped[2] > 0 && shaped[3] == 0);
    assert(shaped[4] == 5000 && shaped[5] == 0);
    stage.close();
    assert(stage.channels() == 0);
}

/** Closes the output, resets the faked system and puts the backend back to its first choice. */
const MoTechAudioOutputApi &fresh() {
    const MoTechAudioOutputApi &out = dfs::sys::audio_output();
    dfs::sys::audio_close();
    g_sdl = {};
    devices_changed(SDL_EVENT_AUDIO_DEVICE_ADDED, 0);
    const MoTechAudioOutputConfig first{"default", MOTECH_SPEAKERS_AUTO, false,
                                        MOTECH_AUDIO_LATENCY_BALANCED};
    assert(out.apply(out.self, &first) == MOTECH_OK);
    assert(out.set_muted(out.self, false) == MOTECH_OK);
    return out;
}

/** A fresh output that already plays. */
const MoTechAudioOutputApi &playing() {
    const MoTechAudioOutputApi &out = fresh();
    assert(dfs::sys::audio_open(48000, pull));
    return out;
}

MoTechAudioOutputConfig config_on(const char *device) {
    return {device, MOTECH_SPEAKERS_AUTO, false, MOTECH_AUDIO_LATENCY_BALANCED};
}

void the_boot_lists_the_default_without_a_sound_system() {
    const MoTechAudioOutputApi &out = fresh();
    assert(out.device_count(out.self) == 1 && g_sdl.audio_refs == 0);
    assert(std::strcmp(out.device_key(out.self, 0), "default") == 0);
    assert(std::strcmp(out.device_label(out.self, 0), "System default") == 0);
    assert(out.device_key(out.self, 1) == nullptr);
}

void a_change_before_the_open_is_kept_for_it() {
    const MoTechAudioOutputApi &out = fresh();
    MoTechAudioOutputConfig config = config_on("default");
    config.latency = MOTECH_AUDIO_LATENCY_LOW;
    assert(out.apply(out.self, &config) == MOTECH_OK && g_sdl.opens == 0);
    assert(dfs::sys::audio_open(48000, pull) && g_sdl.block == "256");
}

void an_open_without_a_rate_or_a_pull_is_refused() {
    fresh();
    assert(!dfs::sys::audio_open(0, pull) && !dfs::sys::audio_open(48000, nullptr));
    assert(g_sdl.opens == 0);
}

void the_open_asks_for_the_default_device_in_stereo() {
    playing();
    assert(g_sdl.asked == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK && g_sdl.spec.channels == 2);
    assert(g_sdl.spec.freq == 48000 && g_sdl.spec.format == SDL_AUDIO_S16);
}

void the_device_is_fed_from_the_pull_in_chunks() {
    playing();
    device_asks(3000 * 4);
    assert(g_pulls == 3 && g_sdl.heard.size() == 3000 * 2 && g_sdl.heard.back() == 1000);
}

void a_muted_output_still_pulls_and_plays_silence() {
    const MoTechAudioOutputApi &out = playing();
    assert(out.set_muted(out.self, true) == MOTECH_OK);
    device_asks(100 * 4);
    assert(g_pulls == 1 && g_sdl.heard == std::vector<int16_t>(200, 0));
}

void a_new_buffer_mode_reopens_the_stream() {
    const MoTechAudioOutputApi &out = playing();
    MoTechAudioOutputConfig config = config_on("default");
    config.latency = MOTECH_AUDIO_LATENCY_SAFE;
    assert(out.apply(out.self, &config) == MOTECH_OK);
    assert(g_sdl.opens == 2 && g_sdl.block == "2048");
}

void the_same_config_does_not_reopen() {
    const MoTechAudioOutputApi &out = playing();
    const MoTechAudioOutputConfig config = config_on("default");
    assert(out.apply(out.self, &config) == MOTECH_OK && g_sdl.opens == 1);
}

void every_device_gets_a_key_of_its_own() {
    const MoTechAudioOutputApi &out = playing();
    assert(out.device_count(out.self) == 4);
    assert(std::strcmp(out.device_key(out.self, 1), "Speakers") == 0);
    assert(std::strcmp(out.device_key(out.self, 2), "Speakers #2") == 0);
    assert(std::strcmp(out.device_label(out.self, 3), "Unnamed output") == 0);
}

void spatial_audio_spreads_over_a_surround_device() {
    const MoTechAudioOutputApi &out = playing();
    MoTechAudioOutputConfig config = config_on("Speakers #2");
    config.spatial = true;
    assert(out.apply(out.self, &config) == MOTECH_OK);
    assert(g_sdl.asked == 12 && g_sdl.spec.channels == 6);
    assert(out.speaker_layouts(out.self) == dfs::sys::layouts_for_channels(6));
    device_asks(10 * 12);
    assert(g_sdl.heard.size() == 60);
}

void a_refused_config_keeps_the_stream() {
    const MoTechAudioOutputApi &out = playing();
    MoTechAudioOutputConfig wide = config_on("default");
    wide.speakers = MOTECH_SPEAKERS_SURROUND71;
    assert(out.apply(out.self, &wide) == MOTECH_ERR_UNSUPPORTED);
    const MoTechAudioOutputConfig gone = config_on("No such device");
    assert(out.apply(out.self, &gone) == MOTECH_ERR_NOT_FOUND);
    MoTechAudioOutputConfig wild = config_on("default");
    wild.latency = MOTECH_AUDIO_LATENCY_COUNT;
    assert(out.apply(out.self, &wild) == MOTECH_ERR_INVALID);
    assert(out.apply(out.self, nullptr) == MOTECH_ERR_INVALID);
    assert(g_sdl.opens == 1 && g_sdl.live);
}

void a_device_that_will_not_open_leaves_the_previous_one_playing() {
    const MoTechAudioOutputApi &out = playing();
    const MoTechAudioOutputConfig next = config_on("Speakers");
    g_sdl.refuse_opens = 1;
    assert(out.apply(out.self, &next) == MOTECH_ERR_IO);
    assert(g_sdl.live && g_sdl.asked == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    assert(std::strcmp(dfs::sys::audio_opened().device, "default") == 0);
}

void a_removed_device_moves_the_output_to_the_default() {
    const MoTechAudioOutputApi &out = playing();
    const MoTechAudioOutputConfig chosen = config_on("Speakers #2");
    assert(out.apply(out.self, &chosen) == MOTECH_OK && g_sdl.asked == 12);
    g_sdl.devices.erase(g_sdl.devices.begin() + 1);
    devices_changed(SDL_EVENT_AUDIO_DEVICE_REMOVED, 12);
    assert(g_sdl.live && g_sdl.asked == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    assert(std::strcmp(dfs::sys::audio_opened().device, "default") == 0);
}

void a_close_stops_the_stream_and_the_sound_system() {
    playing();
    dfs::sys::audio_close();
    assert(!g_sdl.live && g_sdl.audio_refs == 0);
}

void a_stream_that_will_not_resume_fails_the_open() {
    fresh();
    g_sdl.refuse_resume = true;
    assert(!dfs::sys::audio_open(48000, pull));
    assert(!g_sdl.live && !dfs::sys::audio_poll());
    dfs::sys::audio_close();
    assert(g_sdl.audio_refs == 0);
}

/** Started without a device: the sound system stays open, so a device that comes plays. */
void a_device_that_comes_late_plays() {
    fresh();
    g_sdl.refuse_opens = 1;
    assert(!dfs::sys::audio_open(48000, pull));
    assert(!dfs::sys::audio_poll() && !g_sdl.live && g_sdl.audio_refs == 1);
    devices_changed(SDL_EVENT_AUDIO_DEVICE_ADDED, 11);
    assert(dfs::sys::audio_poll() && g_sdl.live);
    assert(g_sdl.asked == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    dfs::sys::audio_close();
    assert(!dfs::sys::audio_poll() && g_sdl.audio_refs == 0);
}

/** A reopen that fails on the new and on the previous device leaves silence until the next choice,
 *  which may be the same config again. */
void a_choice_after_a_failed_reopen_plays() {
    for (const char *next : {"Speakers #2", "default"}) {
        const MoTechAudioOutputApi &out = playing();
        const MoTechAudioOutputConfig lost = config_on("Speakers");
        g_sdl.refuse_opens = 2;
        assert(out.apply(out.self, &lost) == MOTECH_ERR_IO);
        assert(!g_sdl.live && !dfs::sys::audio_poll());
        const MoTechAudioOutputConfig config = config_on(next);
        assert(out.apply(out.self, &config) == MOTECH_OK);
        assert(g_sdl.live && dfs::sys::audio_poll());
    }
}

/** The config as it was is taken even while no device can play it, and a new one is not. */
void a_dead_output_says_so_only_for_a_change() {
    const MoTechAudioOutputApi &out = fresh();
    g_sdl.refuse_opens = 100;
    assert(!dfs::sys::audio_open(48000, pull));
    const MoTechAudioOutputConfig same = config_on("default"), other = config_on("Speakers");
    assert(out.apply(out.self, &same) == MOTECH_OK);
    assert(out.apply(out.self, &other) == MOTECH_ERR_IO);
    assert(std::strcmp(dfs::sys::audio_opened().device, "default") == 0);
}

/** A host without a sound system at the start gets one at the next choice. */
void a_choice_starts_a_missing_sound_system() {
    const MoTechAudioOutputApi &out = fresh();
    g_sdl.refuse_system = true;
    assert(!dfs::sys::audio_open(48000, pull) && g_sdl.audio_refs == 0);
    g_sdl.refuse_system = false;
    const MoTechAudioOutputConfig same = config_on("default");
    assert(out.apply(out.self, &same) == MOTECH_OK && dfs::sys::audio_poll());
    dfs::sys::audio_close();
    assert(g_sdl.audio_refs == 0);
}
} // namespace

/** Runs the checks under the CPU budget. */
int main() {
    test_begin();
    layouts_follow_the_config();
    stage_shapes_the_mix();
    headphones_never_cut_a_loud_mix();
    the_boot_lists_the_default_without_a_sound_system();
    a_change_before_the_open_is_kept_for_it();
    an_open_without_a_rate_or_a_pull_is_refused();
    the_open_asks_for_the_default_device_in_stereo();
    the_device_is_fed_from_the_pull_in_chunks();
    a_muted_output_still_pulls_and_plays_silence();
    a_new_buffer_mode_reopens_the_stream();
    the_same_config_does_not_reopen();
    every_device_gets_a_key_of_its_own();
    spatial_audio_spreads_over_a_surround_device();
    a_refused_config_keeps_the_stream();
    a_device_that_will_not_open_leaves_the_previous_one_playing();
    a_removed_device_moves_the_output_to_the_default();
    a_close_stops_the_stream_and_the_sound_system();
    a_stream_that_will_not_resume_fails_the_open();
    a_device_that_comes_late_plays();
    a_choice_after_a_failed_reopen_plays();
    a_dead_output_says_so_only_for_a_change();
    a_choice_starts_a_missing_sound_system();
    return test_finish();
}
