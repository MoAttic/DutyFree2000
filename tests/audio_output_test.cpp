// SPDX-License-Identifier: GPL-3.0-or-later
// The real output backend of the desktop against the dummy device of SDL: the listed devices,
// open, mute, a change of the buffer mode while sound plays and the refused configs.
#include "dfs_check.h"
#include "sys/sys_public.h"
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

/** Runs every check of the backend. */
int test_main() {
    const MoTechAudioOutputApi &out = dfs::sys::audio_output();
    assert(out.device_count(out.self) >= 1);
    assert(std::strcmp(out.device_key(out.self, 0), "default") == 0);
    assert(std::strcmp(out.device_label(out.self, 0), "System default") == 0);
    assert(out.speaker_layouts(out.self) ==
           ((1u << MOTECH_SPEAKERS_AUTO) | (1u << MOTECH_SPEAKERS_STEREO)));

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

    MoTechAudioOutputConfig bad = config;
    bad.spatial = true;
    assert(out.apply(out.self, &bad) == MOTECH_ERR_UNSUPPORTED);
    bad = config;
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
