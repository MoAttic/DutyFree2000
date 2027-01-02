// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for ADPCM decoding, voice playback, .MSC music playback, stereo mixing, and
// headless silence.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "client/snd_public.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "iop/audio_disc.h"

uint8_t *g_ram;
struct Missing : std::runtime_error {
    using std::runtime_error::runtime_error;
};
[[noreturn]] void shim_missing(const std::string &what) {
    throw Missing(what);
}
void k_call_guest(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {}

static void make_adpcm_block(uint8_t blk[16], uint8_t filter, uint8_t shift, uint8_t flags,
                             int8_t nibble) {
    blk[0] = static_cast<uint8_t>(((filter & 0x0f) << 4) | (shift & 0x0f));
    blk[1] = flags;
    uint8_t n = static_cast<uint8_t>(nibble & 0x0f);
    uint8_t pair = static_cast<uint8_t>(n | (n << 4));
    for (int i = 2; i < 16; ++i)
        blk[i] = pair;
}

static void dirrec(std::vector<uint8_t> &d, uint32_t lba, uint32_t size, uint8_t flags,
                   const std::string &name) {
    size_t at = d.size();
    uint8_t len = static_cast<uint8_t>(33 + name.size() + ((name.size() & 1) ? 0 : 1));
    d.resize(at + len, 0);
    d[at] = len;
    std::memcpy(&d[at + 2], &lba, 4);
    std::memcpy(&d[at + 10], &size, 4);
    d[at + 25] = flags;
    d[at + 32] = static_cast<uint8_t>(name.size());
    std::memcpy(&d[at + 33], name.data(), name.size());
}

static std::string make_msc_disc(const std::vector<uint8_t> &msc_bytes) {
    std::string path = "/mixer_disc.iso";
    uint32_t file_sectors = static_cast<uint32_t>((msc_bytes.size() + 2047) / 2048);
    std::vector<uint8_t> img((20 + file_sectors + 2) * 2048, 0);
    uint8_t *pvd = &img[16 * 2048];
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    std::vector<uint8_t> root;
    dirrec(root, 17, 2048, 2, std::string(1, '\0'));
    dirrec(root, 17, 2048, 2, std::string(1, '\1'));
    dirrec(root, 18, 2048, 2, "MUSIC");
    std::memcpy(&img[17 * 2048], root.data(), root.size());
    std::vector<uint8_t> music;
    dirrec(music, 18, 2048, 2, std::string(1, '\0'));
    dirrec(music, 17, 2048, 2, std::string(1, '\1'));
    dirrec(music, 20, static_cast<uint32_t>(msc_bytes.size()), 0, "1027.MSC;1");
    std::memcpy(&img[18 * 2048], music.data(), music.size());
    std::memcpy(pvd + 156, root.data(), 34);
    pvd[156] = 34;
    uint32_t l = 17, n = 2048;
    std::memcpy(pvd + 158, &l, 4);
    std::memcpy(pvd + 166, &n, 4);
    std::memcpy(&img[20 * 2048], msc_bytes.data(), msc_bytes.size());
    dfs::test::fake_disk().put(path, {reinterpret_cast<const char *>(img.data()), img.size()});
    return path;
}

static void test_adpcm_decoder() {
    // Filter 0, shift 8 => nibble * 16.
    uint8_t blk[16]{};
    make_adpcm_block(blk, 0, 8, 4, 3);
    int16_t out[28]{};
    int32_t h1 = 0, h2 = 0;
    uint8_t fl = audio_decode_adpcm_block(blk, out, h1, h2);
    CHECK(fl == 4);
    CHECK(out[0] == 48 && out[27] == 48);

    // Filter 0, negative nibble (-2 * 256 = -512 at shift 4).
    make_adpcm_block(blk, 0, 4, 1, -2);
    h1 = 0;
    h2 = 0;
    fl = audio_decode_adpcm_block(blk, out, h1, h2);
    CHECK(fl == 1);
    CHECK(out[0] == -512 && out[27] == -512);

    // Filters 1..4 accumulate history cleanly and saturate within [-32768, 32767].
    for (uint8_t filt = 1; filt <= 4; ++filt) {
        make_adpcm_block(blk, filt, 2, 0, 5);
        h1 = 1000;
        h2 = -500;
        audio_decode_adpcm_block(blk, out, h1, h2);
        CHECK(out[0] > 1000);
        CHECK(out[27] <= 32767 && out[27] >= -32768);
    }

    // Shift > 12 clamps to shift 9 (nibble * 8) and saturates at +32767 for large predictors.
    make_adpcm_block(blk, 0, 15, 2, 4);
    h1 = 0;
    h2 = 0;
    fl = audio_decode_adpcm_block(blk, out, h1, h2);
    CHECK(fl == 2);
    CHECK(out[0] == 32);
}

static void test_spu2_voices() {
    sound_reset();
    audio_reset();
    sound_set_master(0, {0x3fff, 0x3fff});

    // Two ADPCM blocks at 0x5010 of sound memory. Block 0: loop start (flag 4), positive sample.
    // Block 1: one-shot end (flag 1).
    uint8_t samples[32]{};
    make_adpcm_block(samples, 0, 4, 4, 2);      // +512
    make_adpcm_block(samples + 16, 0, 4, 1, 2); // +512, end
    sound_spu_write(0x5010, samples, sizeof samples);
    CHECK(std::memcmp(sound_spu_ram() + 0x5010, samples, sizeof samples) == 0);

    // Voice 0 on core 0: left-only pan, pitch 0x1000 (48 kHz), instant attack, full sustain level
    // and an instant release.
    SoundVoiceTone &tone = sound_voice_tone(0, 0);
    tone = {0x3fff, 0, 0x1000, 0x80ff, 0xdfe0, 0x5010};
    sound_key_on(0, 1);

    std::vector<int16_t> pcm(128 * 2, 0);
    audio_render_frames(pcm.data(), 64);
    CHECK(pcm[2] > 200 && pcm[3] == 0); // stereo panning: L non-zero, R zero
    CHECK(!sound_voice(0, 0).active);   // 56 samples < 64 frames, so the one-shot ended

    // Pitch test & loop repeat test: block 0 (flag 4), block 1 (flag 3 = end+repeat).
    samples[17] = 3; // flag 1|2 on block 1
    sound_spu_write(0x5010, samples, sizeof samples);
    tone = {0, 0x3fff, 0x2000, 0x80ff, 0xdfe0, 0x5010}; // right only, 2x pitch (96 kHz)
    sound_key_on(0, 1);
    audio_render_frames(pcm.data(), 128);
    CHECK(pcm[10] == 0 && pcm[11] > 200); // R non-zero, L zero
    CHECK(sound_voice(0, 0).active);      // still looping past 128 frames (256 source samples > 56)

    // Key-off fades smoothly to silence and ends the voice.
    sound_key_off(0, 1);
    CHECK(!sound_voice(0, 0).active);
    audio_render_frames(pcm.data(), 128);
    CHECK(pcm[127 * 2] == 0 && pcm[127 * 2 + 1] == 0);
}

static void test_stream_msc_and_saturation() {
    sound_reset();
    audio_reset();

    // Build a 0x10000-byte stereo .MSC pair: L (+512) in first 0x8000, R (-512) in second 0x8000.
    std::vector<uint8_t> msc(0x10000, 0);
    for (size_t off = 0; off < 0x8000; off += 16) {
        make_adpcm_block(&msc[off], 0, 4, 0, 4);           // L = +1024
        make_adpcm_block(&msc[0x8000 + off], 0, 4, 0, -4); // R = -1024
    }
    std::string iso = make_msc_disc(msc);
    CHECK(cd_open(iso.c_str()));
    audio_init(cd_audio_source());

    sound_track("cdrom0:\\MUSIC\\1027.MSC;1");
    CHECK(!sound_volume((0x3fffu << 16) | 0x3fffu)); // the level it starts at
    sound_play(true);

    // The music fades in and out over 5 ms, 240 frames, so the last frame of a render tells.
    std::vector<int16_t> pcm(256 * 2, 0);
    audio_render_frames(pcm.data(), 256);
    CHECK(pcm[255 * 2] > 400 && pcm[255 * 2 + 1] < -400);

    // Pause -> silence.
    sound_play(false);
    audio_render_frames(pcm.data(), 256);
    CHECK(pcm[255 * 2] == 0 && pcm[255 * 2 + 1] == 0);

    // Resume -> non-zero audio continues.
    sound_play(true);
    audio_render_frames(pcm.data(), 256);
    CHECK(pcm[255 * 2] > 400 && pcm[255 * 2 + 1] < -400);

    // Limiter test: three loud SPU2 voices on top of STREAM exceed full scale after the headroom.
    sound_set_master(0, {0x3fff, 0x3fff});
    uint8_t loud[32]{};
    make_adpcm_block(loud, 0, 0, 4, 7);      // 7 * 4096 = +28672
    make_adpcm_block(loud + 16, 0, 0, 3, 7); // loop
    sound_spu_write(0x5010, loud, sizeof loud);
    for (unsigned v = 0; v < 3u; ++v) {
        sound_voice_tone(0, v) = {0x3fff, 0x3fff, 0x1000, 0x80ff, 0, 0x5010};
    }
    sound_key_on(0, 0x7);
    audio_render_frames(pcm.data(), 64);
    CHECK(pcm[10 * 2] == 31655); // turned down to the ceiling without wraparound
    CHECK(audio_stats().limiter_touches > 0);
    CHECK(audio_stats().mix_clipped[0] == 0 && audio_stats().mix_clipped[1] == 0);

    // Stop/close stream -> stream stops playing.
    sound_track("");
    CHECK(!sound_stream_playing() && sound_stream_track()[0] == 0);
    sound_key_off(0, 0x7);
    audio_render_frames(pcm.data(), 256);
    CHECK(pcm[255 * 2] == 0 && pcm[255 * 2 + 1] == 0);
}

// Tick rates that no console ran at still owe exact sound: 984 Hz and 37 Hz for three seconds.
static void test_odd_tick_rate(uint64_t hz) {
    constexpr uint64_t seconds = 3;
    {
        sound_reset();
        audio_reset();
        uint8_t blocks[32]{};
        make_adpcm_block(blocks, 0, 4, 4, 2);      // +512, loop start
        make_adpcm_block(blocks + 16, 0, 4, 3, 2); // +512, repeat
        sound_spu_write(0, blocks, sizeof blocks);
        sound_set_master(0, {0x3fff, 0x3fff});
        sound_voice_tone(0, 0) = {0x3fff, 0x3fff, 0x1000, 0x80ff, 0xdfe0, 0};
        sound_key_on(0, 1);
        const uint64_t period = 1000000000ull / hz;
        audio_set_tick_ns(period);
        for (uint64_t tick = 0; tick < hz * seconds; ++tick)
            audio_tick();
        const auto &stats = audio_stats();
        CHECK(stats.frames == hz * seconds * 48000 * period / 1000000000ull);
        // Every frame after the first carries the tone, so no block was lost or played twice.
        CHECK(stats.mixed_nonzero_frames + 1 == stats.frames);
        CHECK(stats.mixed_peak > 250 && stats.mixed_peak <= 256);
    }
}

static void test_headless_silence() {
    sound_reset();
    audio_reset();
    CHECK(!audio_host_open());
    CHECK(!audio_host_is_open());
    audio_tick();
    audio_tick();
    const AudioStats &st = audio_stats();
    CHECK(!st.host_open);
    CHECK(st.host_frames_queued == 0);
    CHECK(st.host_frames_played == 0);
    CHECK(st.mixed_nonzero_frames == 0);
}

int main(int argc, char **argv) {
    test_begin();
    std::vector<uint8_t> ram(1 << 20, 0);
    g_ram = ram.data();
    CaseGroup cases(argc, argv);
    cases.run("adpcm_decoder", test_adpcm_decoder);
    cases.run("spu2_voices", test_spu2_voices);
    cases.run("stream_and_saturation", test_stream_msc_and_saturation);
    cases.run("tick_rate_984", [] { test_odd_tick_rate(984); });
    cases.run("tick_rate_37", [] { test_odd_tick_rate(37); });
    cases.run("headless_silence", test_headless_silence);
    return test_finish();
}
