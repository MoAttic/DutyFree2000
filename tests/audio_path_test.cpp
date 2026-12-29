// SPDX-License-Identifier: GPL-3.0-or-later
// The host audio path without a renderer: the audio thread and ring against a fake device whose
// clock the test drives, a device that comes late or is lost, errors on the audio thread, notes
// after a rollback, the dry ring fade, the final limiter and refused input.
#include "client/snd_engine.h"
#include "client/snd_public.h"
#include "client/snd_ring.h"
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

/** True on the thread of the test, whose memory is never refused. */
static thread_local bool t_test_thread = false;
/** While true every other thread gets no memory. */
static std::atomic<bool> g_refuse_memory{false};

void *operator new(size_t size) {
    void *memory = !t_test_thread && g_refuse_memory ? nullptr : std::malloc(size);
    if (memory == nullptr) {
        throw std::bad_alloc();
    }
    return memory;
}
void operator delete(void *memory) noexcept {
    std::free(memory);
}
void operator delete(void *memory, size_t) noexcept {
    std::free(memory);
}

using dfs::client::AudioRing;
using dfs::client::TickCadence;

namespace {
constexpr uint64_t kMicrosPerSecond = 1000000;
constexpr uint64_t kFieldUs = 16683;
constexpr uint64_t kMostOwedFields = 2;
constexpr size_t kIntervals = 57;
constexpr uint64_t kTraceUs = 1500000;

/** The playback callback the fake device was handed. */
void (*g_pull)(int16_t *, size_t) = nullptr;

bool fake_open(int rate, void (*pull)(int16_t *, size_t)) {
    CHECK(rate == static_cast<int>(kAudioRateHz));
    g_pull = pull;
    return true;
}

/** True while the fake device plays. */
bool g_live = false;

bool fake_poll() {
    return g_live;
}

bool broken_open(int, void (*pull)(int16_t *, size_t)) {
    g_pull = pull;
    return false;
}

/** A device that plays from the first ask, and one that is not there yet. */
constexpr AudioHostDevice kDevice{fake_open, [] { return true; }};
constexpr AudioHostDevice kLateDevice{broken_open, fake_poll};

/**
 * A synthetic trace of frame to frame intervals with the shape of the measured stall trace: 57
 * intervals, 1500 ms in all, its longest three stalls among ordinary frames.
 */
std::vector<uint64_t> stall_trace() {
    constexpr std::array<uint64_t, 3> stalls_ms = {358, 64, 63};
    constexpr size_t stall_every = 19, stall_phase = 9;
    uint64_t stalled = 0;
    for (const uint64_t ms : stalls_ms) {
        stalled += ms * 1000;
    }
    const uint64_t plain = kIntervals - stalls_ms.size();
    std::vector<uint64_t> trace;
    uint64_t used = 0, ordinary = 0, next_stall = 0;
    for (size_t i = 0; i < kIntervals; ++i) {
        if (i % stall_every == stall_phase && next_stall < stalls_ms.size()) {
            trace.push_back(stalls_ms[next_stall++] * 1000);
            continue;
        }
        const uint64_t upto = (kTraceUs - stalled) * ++ordinary / plain;
        trace.push_back(upto - used);
        used = upto;
    }
    return trace;
}

/** What the device heard. */
struct Heard {
    uint64_t silent = 0, longest = 0, run = 0, frames = 0;
    bool started = false;

    void take(const std::vector<int16_t> &block) {
        for (size_t f = 0; f * 2 < block.size(); ++f) {
            const bool sound = block[f * 2] != 0 || block[f * 2 + 1] != 0;
            started = started || sound;
            run = started && !sound ? run + 1 : 0;
            silent += started && !sound ? 1 : 0;
            longest = std::max(longest, run);
            ++frames;
        }
    }
};

double millis(uint64_t frames) {
    return static_cast<double>(frames) * 1000.0 / kAudioRateHz;
}

/** Keys a looping voice with a steady level on both channels. */
void hold_a_tone() {
    sound_reset();
    audio_reset();
    uint8_t blocks[32]{4, 4};
    std::fill_n(blocks + 2, 14, uint8_t{0x22});
    std::copy_n(blocks, 16, blocks + 16);
    blocks[17] = 3;
    sound_spu_write(0, blocks, sizeof blocks);
    constexpr SoundCommand queue[] = {{1, 0x0980, 0x3fff}, {1, 0x0a80, 0x3fff}, {1, 0x0000, 0x3fff},
                                      {1, 0x0100, 0x3fff}, {1, 0x0200, 0x1000}, {1, 0x0300, 0x80ff},
                                      {1, 0x0400, 0xdfe0}, {2, 0x1500, 1}};
    for (const auto &entry : queue) {
        sound_command(entry.type, entry.reg, entry.value);
    }
}

/** The device pulls one block at each period up to now, and the audio thread catches up. */
struct Device {
    size_t block;
    std::vector<int16_t> out = std::vector<int16_t>(block * 2);
    uint64_t pulled = 0;
    Heard heard{};

    void run_until(uint64_t now_us) {
        while (pulled * kMicrosPerSecond / kAudioRateHz <= now_us) {
            g_pull(out.data(), block);
            heard.take(out);
            pulled += block;
            audio_sync();
        }
    }
};

/** Replays the trace: the guest owes at most two fields after each interval, however long. */
void replay_has_no_silence(size_t block) {
    hold_a_tone();
    CHECK(audio_host_open(&kDevice));
    Device device{block};
    uint64_t now = 0, next_field = kFieldUs;
    for (const uint64_t interval : stall_trace()) {
        now += interval;
        device.run_until(now);
        uint64_t owed = 0;
        for (; next_field <= now; next_field += kFieldUs) {
            ++owed;
        }
        if (owed > kMostOwedFields) {
            owed = kMostOwedFields;
            next_field = now + kFieldUs;
        }
        for (uint64_t i = 0; i < owed; ++i) {
            audio_tick();
            audio_sync();
        }
    }
    const AudioStats &stats = audio_stats();
    std::printf("replay block=%zu intervals=%zu ms=%.0f silent_ms=%.1f longest_ms=%.1f "
                "ring_silent_ms=%.1f underruns=%llu lowest_fill=%llu\n",
                block, kIntervals, static_cast<double>(now) / 1000.0, millis(device.heard.silent),
                millis(device.heard.longest), millis(stats.silent_frames),
                static_cast<unsigned long long>(stats.host_underruns),
                static_cast<unsigned long long>(stats.lowest_fill_frames));
    CHECK(now == kTraceUs);
    CHECK(device.heard.started);
    CHECK(device.heard.silent == 0);
    CHECK(stats.silent_frames == 0 && stats.host_underruns == 0);
    CHECK(stats.lowest_fill_frames >= block);
    audio_shutdown();
}

/** The same trace when only the guest ticks fill the ring, as a mixer on the guest thread does. */
void ticks_alone_leave_holes(size_t block) {
    AudioRing ring(32768, kAudioRateHz);
    TickCadence cadence = TickCadence::for_period_ns(kAudioRateHz, TickCadence::kNtscFieldNs);
    std::vector<int16_t> field(2 * 1024, 1000), out(2 * block);
    Heard heard;
    uint64_t now = 0, next_field = kFieldUs, pulled = 0;
    for (const uint64_t interval : stall_trace()) {
        now += interval;
        while (pulled * kMicrosPerSecond / kAudioRateHz <= now) {
            ring.pull(out.data(), block);
            heard.take(out);
            pulled += block;
        }
        uint64_t owed = 0;
        for (; next_field <= now; next_field += kFieldUs) {
            ++owed;
        }
        if (owed > kMostOwedFields) {
            owed = kMostOwedFields;
            next_field = now + kFieldUs;
        }
        for (uint64_t i = 0; i < owed; ++i) {
            ring.push(field.data(), cadence.next());
        }
    }
    std::printf("ticks only block=%zu silent_ms=%.1f longest_ms=%.1f underruns=%llu\n", block,
                millis(heard.silent), millis(heard.longest),
                static_cast<unsigned long long>(ring.underruns()));
    CHECK(heard.silent > kAudioRateHz / 4);
}

/** Tick rates no console ran at play without a gap. */
void odd_rates_play_through(uint64_t hz) {
    constexpr size_t block = 512;
    hold_a_tone();
    CHECK(audio_host_open(&kDevice));
    audio_set_tick_ns(1000000000ull / hz);
    Device device{block};
    for (uint64_t tick = 1; tick <= hz / 2; ++tick) {
        device.run_until(tick * kMicrosPerSecond / hz);
        audio_tick();
        audio_sync();
    }
    const AudioStats &stats = audio_stats();
    std::printf("rate hz=%llu silent_ms=%.1f underruns=%llu\n", static_cast<unsigned long long>(hz),
                millis(device.heard.silent), static_cast<unsigned long long>(stats.host_underruns));
    CHECK(device.heard.started && device.heard.silent == 0 && stats.host_underruns == 0);
    audio_shutdown();
}

/** The frames of the loud mix and of one period of its 100 Hz wave. */
constexpr size_t kLoudFrames = 9600, kWavePeriod = 480;

/** A full scale 100 Hz triangle, so that any flattening of the sum shows in the output. */
std::vector<int16_t> &wave() {
    static std::vector<int16_t> samples = [] {
        constexpr int half = kWavePeriod / 2;
        std::vector<int16_t> out;
        for (int i = 0; i < static_cast<int>(kWavePeriod); ++i) {
            const int up = i < half ? i : static_cast<int>(kWavePeriod) - i;
            const auto value = static_cast<int16_t>((up * 2 - half) * 32767 / half);
            out.push_back(value);
            out.push_back(value);
        }
        return out;
    }();
    return samples;
}

/** A looping sound of a class at a gain, with the shortest release and the lowest priority. */
MoTechPlayDesc looped(const MoTechPcm &pcm, uint32_t kind, float gain) {
    return {.pcm = &pcm,
            .audio_class = kind,
            .gain = gain,
            .pan = 0.0f,
            .loop = true,
            .release_us = 0,
            .priority = 0};
}

/** The loudest left sample of the next frames that the audio thread renders. */
int rendered_peak(size_t frames) {
    std::vector<int16_t> out(frames * 2);
    audio_render_frames(out.data(), frames);
    int peak = 0;
    for (size_t f = 0; f < frames; ++f) {
        peak = std::max(peak, std::abs(int{out[f * 2]}));
    }
    return peak;
}

/** The last sound that stops fades out in the mix instead of standing still until the next one, and
 *  the Sound switch silences that fade as well. */
void a_stopped_engine_voice_fades_out() {
    static int16_t level[] = {16000};
    static const MoTechPcm pcm{level, 1, 1, kAudioRateHz};
    constexpr size_t release = kAudioRateHz / 1000 * MOTECH_AUDIO_RELEASE_US / 1000;
    for (const bool switched : {false, true}) {
        sound_reset();
        audio_reset();
        MoTechCvarRegistry *cvars = motech_cvar_registry_create();
        const MoTechAudioApi &engine = audio_plugin(cvars);
        CHECK(motech_cvar_set(cvars, MOTECH_CVAR_S_VOLUME, "1") == MOTECH_OK);
        CHECK(motech_cvar_set(cvars, MOTECH_CVAR_S_SFXVOLUME, "1") == MOTECH_OK);
        const MoTechPlayDesc play = looped(pcm, MOTECH_AUDIO_SFX, 1.0f);
        const int voice = engine.play_pcm(engine.self, &play);
        CHECK(voice > 0 && rendered_peak(100) == 8000);
        CHECK(engine.stop_voice(engine.self, voice) == MOTECH_OK);
        CHECK(engine.stop_voice(engine.self, voice) == MOTECH_ERR_NOT_FOUND);
        CHECK(motech_cvar_set(cvars, kSoundSwitchCvar, switched ? "0" : "1") == MOTECH_OK);
        const int fading = rendered_peak(release / 2);
        CHECK(switched ? fading == 0 : fading > 4000 && fading < 8000);
        CHECK(motech_cvar_set(cvars, kSoundSwitchCvar, "1") == MOTECH_OK);
        const int ending = rendered_peak(release / 2);
        CHECK(ending > 0 && ending <= 4000);
        CHECK(rendered_peak(release) == 0);
        audio_plugin(nullptr);
        motech_cvar_registry_destroy(cvars);
    }
}

/** With every voice taken a louder sound steals the quietest one, and a quieter one is refused. */
void a_full_engine_mixer_steals_the_quietest_voice() {
    sound_reset();
    audio_reset();
    const MoTechAudioApi &engine = audio_plugin(nullptr);
    static const MoTechPcm pcm{wave().data(), kWavePeriod, 2, kAudioRateHz};
    const MoTechPlayDesc quiet = looped(pcm, MOTECH_AUDIO_SFX, 0.25f);
    const MoTechPlayDesc loud = looped(pcm, MOTECH_AUDIO_SFX, 0.5f);
    const MoTechPlayDesc faint = looped(pcm, MOTECH_AUDIO_SFX, 0.125f);
    const int first = engine.play_pcm(engine.self, &quiet);
    CHECK(first > 0);
    for (size_t i = 1; i < MOTECH_AUDIO_MAX_VOICES; ++i) {
        CHECK(engine.play_pcm(engine.self, &loud) > 0);
    }
    CHECK(engine.play_pcm(engine.self, &faint) == MOTECH_ERR_FULL);
    CHECK(engine.play_pcm(engine.self, &loud) > 0);
    CHECK(engine.set_gain(engine.self, first, 1.0f) == MOTECH_ERR_NOT_FOUND);
    audio_plugin(nullptr);
}

/** The Sound switch silences the live voices at once and a music voice is refused. */
void switches_silence_engine_voices() {
    sound_reset();
    audio_reset();
    MoTechCvarRegistry *cvars = motech_cvar_registry_create();
    const MoTechAudioApi &engine = audio_plugin(cvars);
    static const MoTechPcm pcm{wave().data(), kWavePeriod, 2, kAudioRateHz};
    const MoTechPlayDesc song = looped(pcm, MOTECH_AUDIO_MUSIC, 1.0f);
    CHECK(engine.play_pcm(engine.self, &song) == MOTECH_ERR_INVALID);
    for (const uint32_t kind : {MOTECH_AUDIO_SFX, MOTECH_AUDIO_VOICE}) {
        const MoTechPlayDesc play = looped(pcm, kind, 1.0f);
        const int voice = engine.play_pcm(engine.self, &play);
        CHECK(voice > 0);
        const auto loud = [&] {
            std::vector<int16_t> out(kWavePeriod * 2);
            CHECK(engine.mix_frames(engine.self, out.data(), kWavePeriod) == int(kWavePeriod));
            return std::ranges::any_of(out, [](int16_t sample) { return sample != 0; });
        };
        const auto set = [&](const char *name, const char *value) {
            CHECK(motech_cvar_set(cvars, name, value) == MOTECH_OK);
        };
        CHECK(loud());
        set(kSoundSwitchCvar, "0");
        CHECK(!loud());
        CHECK(engine.set_gain(engine.self, voice, 0.5f) == MOTECH_OK);
        CHECK(!loud());
        set(kSoundSwitchCvar, "1");
        set(kMusicSwitchCvar, "0");
        CHECK(loud());
        set(kMusicSwitchCvar, "1");
        CHECK(engine.stop_voice(engine.self, voice) == MOTECH_OK);
    }
    audio_plugin(nullptr);
    motech_cvar_registry_destroy(cvars);
}

/**
 * Two loud voices under a loud wave on the left, rendered in blocks of the size one tick at a rate
 * owes. No sample may reach full scale and the wave must keep its shape at every block size.
 */
std::vector<int16_t> loud_mix_keeps_its_shape(uint64_t hz) {
    sound_reset();
    audio_reset();
    const MoTechAudioApi &engine = audio_plugin(nullptr);
    static const MoTechPcm pcm{wave().data(), kWavePeriod, 2, kAudioRateHz};
    const MoTechPlayDesc play = looped(pcm, MOTECH_AUDIO_SFX, 1.0f);
    CHECK(engine.play_pcm(engine.self, &play) > 0);
    uint8_t blocks[32]{0, 4};
    std::fill_n(blocks + 2, 14, uint8_t{0x77});
    std::copy_n(blocks, 16, blocks + 16);
    blocks[17] = 3;
    sound_spu_write(0, blocks, sizeof blocks);
    sound_command(1, 0x0980, 0x3fff);
    sound_command(1, 0x0a80, 0x3fff);
    for (uint16_t voice = 0; voice < 2; ++voice) {
        const uint16_t at = static_cast<uint16_t>(voice << 1);
        sound_command(1, static_cast<uint16_t>(0x0000 | at), 0x3fff);
        sound_command(1, static_cast<uint16_t>(0x0200 | at), 0x1000);
        sound_command(1, static_cast<uint16_t>(0x0300 | at), 0x80ff);
    }
    sound_command(2, 0x1500, 0x3);
    const size_t step = kAudioRateHz / hz;
    std::vector<int16_t> out(kLoudFrames * 2);
    for (size_t done = 0; done < kLoudFrames; done += step) {
        audio_render_frames(out.data() + done * 2, std::min(step, kLoudFrames - done));
    }
    const AudioStats stats = audio_stats();
    size_t full_scale = 0, flat = 0, longest_flat = 0;
    for (size_t f = 0; f < kLoudFrames; ++f) {
        full_scale += std::abs(int{out[f * 2]}) >= 32767 ? 1u : 0u;
        full_scale += std::abs(int{out[f * 2 + 1]}) >= 32767 ? 1u : 0u;
        // The first period holds the attack, so the shape is judged after it.
        flat = f > kWavePeriod && out[f * 2] == out[f * 2 - 2] ? flat + 1 : 0;
        longest_flat = std::max(longest_flat, flat);
    }
    std::printf("loud hz=%llu frames=%llu sum_peak=%d mixed_peak=%d full_scale=%zu "
                "longest_flat=%zu clipped_mix=%llu limiter_touches=%llu underruns=%llu\n",
                static_cast<unsigned long long>(hz), static_cast<unsigned long long>(stats.frames),
                stats.sum_peak, stats.mixed_peak, full_scale, longest_flat,
                static_cast<unsigned long long>(stats.mix_clipped[0] + stats.mix_clipped[1]),
                static_cast<unsigned long long>(stats.limiter_touches),
                static_cast<unsigned long long>(stats.host_underruns));
    CHECK(stats.frames == kLoudFrames);
    CHECK(full_scale == 0);
    CHECK(longest_flat <= 4);
    CHECK(stats.sum_peak > 32767);
    CHECK(stats.mixed_peak == static_cast<int>(dfs::client::kCeiling));
    CHECK(stats.host_underruns == 0);
    (void)audio_plugin(nullptr);
    return out;
}

/** A dry ring fades out over 5 ms, stays silent and fades back in, at any rate. */
void dry_ring_fades(uint32_t rate) {
    constexpr int16_t level = 24000;
    constexpr size_t block = 512;
    AudioRing ring(16, rate);
    const size_t fade = ring.fade_frames();
    CHECK(fade == rate * 5 / 1000);
    std::vector<int16_t> in(2 * 2048, level), out(2 * block), all;
    const auto pull = [&] {
        ring.pull(out.data(), block);
        all.insert(all.end(), out.begin(), out.end());
    };
    ring.push(in.data(), 2048);
    for (int i = 0; i < 8; ++i) {
        pull();
    }
    ring.push(in.data(), 2048);
    pull();
    const int step = level / static_cast<int>(fade) + 2;
    int previous = 0;
    bool smooth = true;
    for (size_t f = 0; f * 2 < all.size(); ++f) {
        smooth = smooth && std::abs(all[f * 2] - previous) <= step;
        previous = all[f * 2];
    }
    CHECK(smooth);
    CHECK(std::count(all.begin(), all.end(), level) > 0);
    CHECK(ring.underruns() == 1 && ring.silent_frames() > 0);
    CHECK(ring.longest_hole() == ring.silent_frames());
}

/** True when the device hears a sound within a few blocks. */
bool device_hears_sound() {
    Device device{512};
    for (int i = 0; i < 8; ++i) {
        g_pull(device.out.data(), device.block);
        device.heard.take(device.out);
        audio_sync();
    }
    return device.heard.started;
}

/** A run that starts without a device renders its ticks, and a device that comes later plays. */
void a_late_or_lost_device_is_followed() {
    g_live = false;
    hold_a_tone();
    CHECK(!audio_host_open(&kLateDevice) && !audio_host_is_open());
    for (int i = 0; i < 5; ++i) {
        audio_tick();
    }
    CHECK(audio_stats().frames == 4004 && !audio_host_is_open());
    g_live = true;
    audio_tick();
    audio_sync();
    CHECK(audio_host_is_open() && device_hears_sound());
    g_live = false;
    audio_tick();
    const uint64_t frames = audio_stats().frames;
    CHECK(!audio_host_is_open());
    audio_tick();
    CHECK(audio_stats().frames - frames == 800 || audio_stats().frames - frames == 801);
    // A choice in the menu follows the device without a tick.
    g_live = true;
    audio_retune();
    audio_sync();
    CHECK(audio_host_is_open() && device_hears_sound());
    audio_shutdown();
    CHECK(!audio_host_is_open());
}

/** Memory that runs out on the audio thread leaves silence, and a new run sounds again. */
void an_error_on_the_audio_thread_leaves_silence() {
    std::vector<int16_t> out(256 * 2);
    const auto sounds = [&] {
        std::fill(out.begin(), out.end(), int16_t{7});
        audio_render_frames(out.data(), 256);
        return out.back() != 0;
    };
    hold_a_tone();
    CHECK(sounds());
    g_refuse_memory = true;
    sound_track("cdrom0:\\MUSIC\\A_NAME_THAT_NEEDS_MEMORY.MSC;1");
    audio_tick();
    g_refuse_memory = false;
    CHECK(!sounds());
    audio_tick();
    hold_a_tone();
    CHECK(sounds());
}

/** The gate the disc of the slow song waits at. */
std::atomic<bool> g_disc_answers{false};

bool find_song(const char *, uint32_t *size, uint32_t *sector) {
    *size = 160;
    *sector = 1;
    return true;
}

/** A steady song that the disc gives once the gate opens. */
uint32_t read_slowly(uint32_t, uint32_t count, uint8_t *dst) {
    g_disc_answers.wait(false);
    std::memset(dst, 0x44, 160);
    for (size_t block = 0; block < 160; block += 16) {
        dst[block] = 4;
        dst[block + 1] = 0;
    }
    return count;
}

/** Without a device a tick goes on while a song loads, and a render call waits for the song. */
void a_tick_never_waits_for_a_song() {
    g_disc_answers = false;
    sound_reset();
    audio_reset();
    audio_init({find_song, read_slowly});
    sound_track("song");
    sound_play(true);
    audio_tick();
    audio_tick();
    CHECK(!g_disc_answers && audio_stats().stream_nonzero_frames == 0);
    CHECK(audio_stats().frames == 1601);
    g_disc_answers = true;
    g_disc_answers.notify_all();
    audio_render_frames(nullptr, 512);
    CHECK(audio_stats().stream_nonzero_frames > 256);
    sound_reset();
    audio_reset();
    audio_init();
}

/** One voice of the mix engine whose tick clock the test moves by hand. */
struct Jumps {
    /** The start of a loud loop, of a quiet one and of one without a sound. */
    static constexpr uint32_t kLoud = 0, kQuiet = 32, kMute = 64;
    static constexpr AudioDisc disc{};
    dfs::client::Report report{};
    dfs::client::MixMeter meter{};
    std::unique_ptr<dfs::client::Engine> engine =
        std::make_unique<dfs::client::Engine>(disc, report, meter, false);
    dfs::client::Snapshot regs{};

    /** The memory of the chip with the three loops. */
    static std::vector<uint8_t> memory() {
        std::vector<uint8_t> ram(kSpuRamBytes);
        const auto loop = [&](uint32_t at, uint8_t nibbles) {
            for (const uint32_t block : {at, at + 16}) {
                std::fill_n(ram.begin() + block, 16, nibbles);
                ram[block] = 4;
                ram[block + 1] = block == at ? 4 : 3;
            }
        };
        loop(kLoud, 0x44);
        loop(kQuiet, 0x11);
        loop(kMute, 0);
        return ram;
    }

    Jumps() {
        regs.master[0] = {1.0f, 1.0f};
        SoundVoiceState &voice = regs.voices[0][0];
        voice.voll = voice.volr = 0x3fff;
        voice.pitch = 0x1000;
        voice.adsr1 = 0x80ff;
        voice.adsr2 = 0xdfe0;
    }

    /** Moves the engine to a clock that has a playing note of a count and a start. */
    void jump(uint64_t count, uint32_t start, uint64_t offs = 0) {
        SoundVoiceState &voice = regs.voices[0][0];
        voice.key_on_seq = count;
        voice.key_off_seq = offs;
        voice.released = false;
        voice.ssa = start;
        dfs::client::Rebase to{};
        to.ram = memory();
        dfs::client::VoiceCursor &at = to.voices[0][0];
        dfs::client::key_on_cursor(at, voice);
        at.stage = dfs::client::EnvelopePhase::kSustain;
        at.level = dfs::client::kEnvelopeMax;
        engine->apply(to);
        engine->apply(regs, nullptr);
    }

    /** The left samples of the next frames. */
    std::vector<int> play(size_t frames) {
        std::vector<int16_t> out(frames * 2), bus(frames * 2);
        engine->render(out.data(), frames, bus.data(), true);
        std::vector<int> left;
        for (size_t f = 0; f < frames; ++f) {
            left.push_back(out[f * 2]);
        }
        return left;
    }
};

/** The levels of the loud and the quiet loop after the headroom of the bus. */
bool near(int level, int wanted) {
    return std::abs(level - wanted) <= 2;
}

/** After a rollback another sound of the same count takes over, and the old one fades out. */
void a_jump_tells_notes_of_one_count_apart() {
    Jumps at;
    at.jump(1, Jumps::kLoud);
    CHECK(near(at.play(300).back(), 512));
    at.jump(1, Jumps::kMute);
    const std::vector<int> fading = at.play(300);
    CHECK(fading.front() > 500 && std::is_sorted(fading.rbegin(), fading.rend()));
    CHECK(near(fading[120], 256) && fading[240] == 0 && fading.back() == 0);
    at.jump(1, Jumps::kQuiet);
    CHECK(near(at.play(300).back(), 128));
}

/** A second jump inside a fade keeps what is left of it. */
void a_jump_in_a_fade_keeps_it() {
    Jumps at;
    at.jump(1, Jumps::kLoud);
    at.play(300);
    at.jump(1, Jumps::kMute);
    const int before = at.play(100).back();
    at.jump(2, Jumps::kMute);
    const std::vector<int> rest = at.play(200);
    CHECK(before > 200 && std::abs(rest.front() - before) <= 4);
    CHECK(rest[140] == 0);
}

/** The same note goes on, and a key off that a rollback took back is forgotten. */
void a_jump_keeps_the_note_that_sounds() {
    Jumps at;
    at.jump(1, Jumps::kLoud);
    at.play(300);
    at.jump(1, Jumps::kLoud);
    for (const int level : at.play(300)) {
        CHECK(near(level, 512));
    }
    SoundVoiceState &voice = at.regs.voices[0][0];
    voice.key_off_seq = 1;
    voice.released = true;
    at.engine->apply(at.regs, nullptr);
    CHECK(at.play(300).back() == 0);
    at.jump(1, Jumps::kLoud);
    CHECK(near(at.play(300).back(), 512));
}

/** The key events of one tick count in their order. */
void keys_of_one_tick_keep_their_order() {
    std::vector<int16_t> out(256 * 2);
    const auto last_after = [&](std::initializer_list<uint16_t> keys) {
        hold_a_tone();
        for (const uint16_t key : keys) {
            sound_command(2, key, 1);
        }
        audio_render_frames(out.data(), 256);
        return static_cast<int>(out.back());
    };
    constexpr uint16_t on = 0x1500, off = 0x1600;
    CHECK(last_after({}) > 200);
    CHECK(last_after({off}) == 0);
    CHECK(last_after({off, on}) > 200);
    CHECK(last_after({off, on, off}) == 0);
    CHECK(sound_clock().voices[0][0].playing == false);
}

template <class Error, class Call> bool refuses(Call &&call) {
    try {
        call();
    } catch (const Error &) {
        return true;
    }
    return false;
}

void refuses_bad_input() {
    sound_reset();
    audio_reset();
    CHECK(refuses<std::invalid_argument>([] { audio_render_frames(nullptr, SIZE_MAX); }));
    const uint64_t period = audio_tick_ns();
    audio_set_tick_ns(0);
    CHECK(audio_tick_ns() == period);
    g_live = false;
    CHECK(!audio_host_open(&kLateDevice));
    CHECK(!audio_host_is_open());
    CHECK(audio_host_open(&kDevice));
    CHECK(refuses<std::logic_error>([] { audio_render_frames(nullptr, 16); }));
    audio_shutdown();
    auto headless = dfs::sys::fake_diagnostics();
    headless.headless = true;
    dfs::sys::set_diagnostics(headless);
    CHECK(!audio_host_open(&kDevice));
}
} // namespace

int main(int argc, char **argv) {
    t_test_thread = true;
    test_begin();
    CaseGroup cases(argc, argv);
    auto windowed = dfs::sys::fake_diagnostics();
    windowed.headless = false;
    dfs::sys::set_diagnostics(windowed);
    for (const size_t block : {size_t{256}, size_t{512}, size_t{1024}}) {
        cases.run("ticks_alone", [&] { ticks_alone_leave_holes(block); });
        cases.run("replay", [&] { replay_has_no_silence(block); });
    }
    cases.run("rate_984", [] { odd_rates_play_through(984); });
    cases.run("rate_37", [] { odd_rates_play_through(37); });
    cases.run("release", a_stopped_engine_voice_fades_out);
    cases.run("steal", a_full_engine_mixer_steals_the_quietest_voice);
    cases.run("loud", [] {
        const std::vector<int16_t> whole = loud_mix_keeps_its_shape(5);
        CHECK(loud_mix_keeps_its_shape(37) == whole);
        CHECK(loud_mix_keeps_its_shape(984) == whole);
    });
    cases.run("fades", [] {
        dry_ring_fades(48000);
        dry_ring_fades(44100);
    });
    cases.run("switches", switches_silence_engine_voices);
    cases.run("late_device", a_late_or_lost_device_is_followed);
    cases.run("thread_error", an_error_on_the_audio_thread_leaves_silence);
    cases.run("slow_song", a_tick_never_waits_for_a_song);
    cases.run("key_order", keys_of_one_tick_keep_their_order);
    cases.run("jump_other_note", a_jump_tells_notes_of_one_count_apart);
    cases.run("jump_in_fade", a_jump_in_a_fade_keeps_it);
    cases.run("jump_same_note", a_jump_keeps_the_note_that_sounds);
    // Last, since it leaves the run headless.
    cases.run("refusals", refuses_bad_input);
    return test_finish();
}
