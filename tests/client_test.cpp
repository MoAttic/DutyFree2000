// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_public.h"
#include "client/snd_public.h"
#include "dfs_check.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <vector>

// Plays a looping voice with a steady level of 2 * 256 on both channels.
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
        assert(motech_cvar_set(cvars, kSfxVolumeCvar, sfx) == MOTECH_OK);
        // 1500 frames cross the end of the bus, so the voices must follow the cursor around it.
        std::vector<int16_t> out(1500 * 2);
        audio_render_frames(out.data(), 1500);
        for (int16_t s : out)
            assert(std::abs(s - out.back()) <= 1);
        return int(out.back());
    };
    audio_render_frames(nullptr, 100);
    const int full = level("1", "0", "1");
    assert(full > 500 && full <= 512);
    assert(std::abs(level("0.5", "1", "1") - full / 2) <= 1);
    assert(std::abs(level("1", "1", "0.25") - full / 4) <= 1);
    assert(level("0", "1", "1") == 0 && level("1", "1", "0") == 0);
    assert(level("1", "0", "1") == full);
    audio_plugin(nullptr);
    motech_cvar_registry_destroy(cvars);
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

    InputOptions options{};
    options.bindings[0][14][0] = InputOptions::default_binding;
    options.bindings[1][11][0] = binding::rt;
    bool keys[64]{};
    keys[44] = true;
    float look[2]{};
    binding::apply(options,
                   {keys, {}, look, false, false, false, true, true, 1u << binding::right_trigger});
    assert(pad_held(0) == 0x4800);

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
    assert(stereo[2] > 400 && stereo[3] == 0);
    assert(!sound_voice_keys(0) && sound_voice_endx(0) == 1);
    audio_reset();
    audio_set_vblank_ns(20000000);
    audio_vblank();
    assert(audio_stats().frames == 960);

    // Deadzone clamping prevents division by zero at 100 and negative deadzones.
    assert(std::isfinite(binding::axis(32767, 100)) && binding::axis(32767, 100) == 1.0f);
    assert(std::isfinite(binding::axis(-32768, 100)) && binding::axis(-32768, 100) == -1.0f);
    assert(std::isfinite(binding::axis(0, 100)) && binding::axis(0, 100) == 0.0f);
    assert(std::isfinite(binding::axis(16384, -10)) && binding::axis(16384, -10) > 0.0f);

    volumes_follow_the_cvars();
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
