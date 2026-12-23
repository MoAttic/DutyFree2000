// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_public.h"
#include "client/snd_public.h"
#include "dfs_check.h"
#include <algorithm>
#include <cassert>
#include <cmath>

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

    // Volume clamping prevents negative or over-100 host gains.
    audio_host_volume(-50, 200, 200);
    int16_t muted[16];
    std::fill_n(muted, 16, int16_t(1234));
    audio_render_frames(muted, 8);
    for (int16_t s : muted)
        assert(s == 0);
    audio_host_volume(100, 100, 100);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
