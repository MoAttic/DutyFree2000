// SPDX-License-Identifier: GPL-3.0-or-later
// The real output backend of the desktop against the dummy device of SDL: the listed devices,
// open, mute, a change of the buffer mode, speakers and spatial audio while sound plays, the
// refused configs, and the MoTech output stage that the mix passes.
#include "dfs_check.h"
#include "sys/sys_audio_output.h"
#include "sys/sys_public.h"
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <thread>

namespace {
std::atomic<int> pulls{0};

/** Hands the device silence and counts the pull. */
void pull(int16_t *out, size_t frames) {
    std::memset(out, 0, frames * 2 * sizeof(int16_t));
    ++pulls;
}

/** True once the device asked for sound again, within two seconds. */
bool plays() {
    const int before = pulls.load();
    for (int wait = 0; wait < 200 && pulls.load() == before; ++wait) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pulls.load() != before;
}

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

/** The stage passes stereo on to the bit, crosses the head on headphones and spreads over 5.1. */
void stage_shapes_the_mix() {
    constexpr size_t frames = 2048;
    static std::array<int16_t, frames * 2> in{};
    static std::array<int16_t, frames * 8> shaped{};
    for (size_t i = 0; i < in.size(); ++i) {
        in[i] = static_cast<int16_t>(i % 2 == 0 ? INT16_MIN + static_cast<int>(i) : INT16_MAX);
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

/** Runs every check of the backend. */
int test_main() {
    layouts_follow_the_config();
    stage_shapes_the_mix();
    const MoTechAudioOutputApi &out = dfs::sys::audio_output();
    assert(out.device_count(out.self) >= 1);
    assert(std::strcmp(out.device_key(out.self, 0), "default") == 0);
    assert(std::strcmp(out.device_label(out.self, 0), "System default") == 0);
    assert((out.speaker_layouts(out.self) & (1u << MOTECH_SPEAKERS_HEADPHONES)) != 0);

    MoTechAudioOutputConfig config = dfs::sys::audio_opened();
    assert(std::strcmp(config.device, "default") == 0 && !config.spatial);
    assert(config.latency == MOTECH_AUDIO_LATENCY_BALANCED);
    // A change before the open is kept for it.
    config.latency = MOTECH_AUDIO_LATENCY_LOW;
    assert(out.apply(out.self, &config) == MOTECH_OK);
    assert(dfs::sys::audio_opened().latency == MOTECH_AUDIO_LATENCY_LOW);

    assert(dfs::sys::audio_open(48000, pull) && plays());
    assert(out.set_muted(out.self, true) == MOTECH_OK && plays());
    assert(out.set_muted(out.self, false) == MOTECH_OK);
    config.latency = MOTECH_AUDIO_LATENCY_SAFE;
    assert(out.apply(out.self, &config) == MOTECH_OK && plays());

    // The dummy device is stereo. Spatial audio and headphones reopen it while sound plays.
    assert(out.speaker_layouts(out.self) == dfs::sys::layouts_for_channels(2));
    config.spatial = true;
    assert(out.apply(out.self, &config) == MOTECH_OK && plays());
    config.speakers = MOTECH_SPEAKERS_HEADPHONES;
    assert(out.apply(out.self, &config) == MOTECH_OK && plays());
    assert(dfs::sys::audio_opened().spatial &&
           dfs::sys::audio_opened().speakers == MOTECH_SPEAKERS_HEADPHONES);

    MoTechAudioOutputConfig bad = config;
    bad.speakers = MOTECH_SPEAKERS_SURROUND51;
    assert(out.apply(out.self, &bad) == MOTECH_ERR_UNSUPPORTED);
    bad = config;
    bad.device = "No such device";
    assert(out.apply(out.self, &bad) == MOTECH_ERR_NOT_FOUND);
    bad = config;
    bad.latency = MOTECH_AUDIO_LATENCY_COUNT;
    assert(out.apply(out.self, &bad) == MOTECH_ERR_INVALID);
    assert(plays() && dfs::sys::audio_opened().latency == MOTECH_AUDIO_LATENCY_SAFE);

    dfs::sys::audio_close();
    assert(!plays());
    return 0;
}
} // namespace

/** Runs the checks under the CPU budget. */
int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
