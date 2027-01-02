// SPDX-License-Identifier: GPL-3.0-or-later
// The voices, the sound memory and the music track that the game drives, and where every voice and
// the music stand on the guest tick clock. That position is saved state.
#include "snd_public.h"
#include "sys/sys_report.h"
#include "sys/sys_watch.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
constexpr uint32_t kSpuRamMask = static_cast<uint32_t>(kSpuRamBytes - 1);
constexpr unsigned kCores = kSoundCores;
constexpr unsigned kVoices = kSoundVoices;
constexpr uint32_t kStreamVolumeDefault = 0x3fff3fffu;

/** What the game set on the sound chip and on the music. */
struct State {
    std::array<std::array<SoundVoiceState, kVoices>, kCores> voices{};
    std::array<SoundMaster, kCores> master{};
    uint32_t stream_volume = kStreamVolumeDefault;
    uint64_t stream_epoch = 1;
    std::string stream_track;
    unsigned stream_state = kStreamStopped;
};

/** The one sound state, built on first use so its construction cannot throw during start up. */
State &state() {
    static State instance;
    return instance;
}

/** The memory of the chip. It keeps its place for the life of the process, since a save may watch
 *  it. */
dfs::sys::WatchedMemory &spu_memory() {
    static dfs::sys::WatchedMemory memory{kSpuRamBytes};
    return memory;
}

/** Clears SPU RAM here and on the audio thread. */
void clear_spu_memory() {
    std::ranges::fill(spu_memory().bytes(), uint8_t{0});
    audio_upload(0, nullptr, kSpuRamBytes);
}

/** Moves one voice on the tick clock by the frames of a tick. */
void run_cursor(unsigned core, unsigned voice, size_t frames) {
    dfs::client::VoiceCursor &at = sound_clock().voices[core][voice];
    const SoundVoiceState &vs = sound_voice(core, voice);
    const uint8_t *ram = sound_spu_ram();
    dfs::client::sync_cursor_keys(at, vs);
    for (size_t f = 0; f < frames && at.playing; ++f) {
        if (!dfs::client::step_envelope(at, vs) || vs.pitch == 0u) {
            continue;
        }
        if (at.sample_idx >= dfs::client::kAdpcmSamples) {
            dfs::client::enter_block(at, ram);
        }
        const bool ended = dfs::client::advance_cursor(
            at, vs.pitch, [](uint8_t) {}, [&] { dfs::client::enter_block(at, ram); });
        if (ended) {
            sound_voice_ended(core, voice);
        }
    }
}
} // namespace

void sound_spu_reset() {
    State &g = state();
    g.voices = {};
    g.master = {};
    clear_spu_memory();
}

SoundVoiceTone &sound_voice_tone(unsigned core, unsigned voice) {
    return state().voices.at(core).at(voice);
}

void sound_key_on(unsigned core, uint32_t mask) {
    auto &voices = state().voices.at(core);
    for (unsigned v = 0; v < kVoices; ++v) {
        if ((mask & (1u << v)) != 0u) {
            voices[v].active = true;
            voices[v].released = false;
            ++voices[v].key_on_seq;
        }
    }
}

void sound_key_off(unsigned core, uint32_t mask) {
    auto &voices = state().voices.at(core);
    for (unsigned v = 0; v < kVoices; ++v) {
        if ((mask & (1u << v)) != 0u) {
            voices[v].active = false;
            voices[v].released = true;
            ++voices[v].key_off_seq;
        }
    }
}

void sound_set_master(unsigned core, SoundMaster master) {
    state().master.at(core) = master;
}

SoundMaster sound_master(unsigned core) {
    return state().master.at(core);
}

void sound_track(const char *track) {
    State &g = state();
    if (track != nullptr) {
        g.stream_track = track;
    }
    g.stream_state = kStreamStopped;
    ++g.stream_epoch;
}

void sound_play(bool playing) {
    state().stream_state = playing ? kStreamPlaying : kStreamPaused;
}

bool sound_volume(uint32_t value) {
    State &g = state();
    if (g.stream_volume == value) {
        return false;
    }
    g.stream_volume = value;
    return true;
}

void sound_spu_write(uint32_t spu_addr, const void *src, uint32_t size) {
    if (src == nullptr || size == 0) {
        return;
    }
    const auto *p = static_cast<const uint8_t *>(src);
    uint32_t addr = spu_addr & kSpuRamMask;
    uint32_t left = size;
    while (left > 0) {
        const uint32_t chunk = std::min<uint32_t>(left, static_cast<uint32_t>(kSpuRamBytes - addr));
        std::memcpy(spu_memory().data() + addr, p, chunk);
        p += chunk;
        left -= chunk;
        addr = 0;
    }
    audio_upload(spu_addr, src, size);
}

void sound_reset() {
    state() = State{};
    clear_spu_memory();
}

SoundClock &sound_clock() {
    static SoundClock clock;
    return clock;
}

void sound_clock_reset() {
    sound_clock() = SoundClock{};
}

void sound_clock_sync_stream(const AudioDisc &disc) {
    SoundClock &clock = sound_clock();
    StreamCursor &music = clock.stream;
    const uint64_t epoch = sound_stream_epoch();
    // A state that was loaded names the place its track had when it was saved.
    if (epoch == music.seen_epoch && !clock.rebased) {
        return;
    }
    if (epoch != music.seen_epoch) {
        music = StreamCursor{};
        music.seen_epoch = epoch;
        music.track = sound_stream_track();
    }
    music.disc_lsn = music.file_size = 0;
    uint32_t size = 0;
    uint32_t lsn = 0;
    if (!music.track.empty() && disc.find != nullptr &&
        disc.find(music.track.c_str(), &size, &lsn)) {
        music.disc_lsn = lsn;
        music.file_size = size;
    }
}

void sound_clock_run(size_t frames) {
    for (unsigned core = 0; core < kCores; ++core) {
        for (unsigned voice = 0; voice < kVoices; ++voice) {
            run_cursor(core, voice, frames);
        }
    }
    StreamCursor &music = sound_clock().stream;
    if (sound_stream_playing() && music.file_size >= kStreamMinBytes) {
        music.frames += frames;
    }
}

void audio_set_tick_ns(uint64_t ns) {
    if (ns == 0) {
        return;
    }
    SoundClock &clock = sound_clock();
    clock.vblank_ns = ns;
    clock.cadence = dfs::client::TickCadence::for_period_ns(kAudioRateHz, ns);
}

uint64_t audio_tick_ns() {
    return sound_clock().vblank_ns;
}

// Only the positions on the tick clock are state. What the audio thread holds is not.
void walk_mixer(dfs::guest::StateIo &io) {
    using dfs::guest::fields;
    SoundClock &clock = sound_clock();
    for (auto &core : clock.voices) {
        for (dfs::client::VoiceCursor &v : core) {
            fields(io, v.playing, v.end_after_block, v.seen_on_seq, v.seen_off_seq, v.start,
                   v.cur_addr, v.next_addr, v.lsa, v.sample_idx, v.phase, v.stage, v.level,
                   v.env_clock);
        }
    }
    StreamCursor &music = clock.stream;
    fields(io, music.seen_epoch, music.disc_lsn, music.file_size, music.frames);
    dfs::guest::walk_bytes(io, music.track);
    uint64_t remainder = clock.cadence.remainder(), period = clock.vblank_ns;
    fields(io, period, remainder, clock.vblank_count);
    if (io.loading()) {
        if (period != clock.vblank_ns) {
            audio_set_tick_ns(period);
        }
        clock.cadence.resume_at(remainder);
        clock.rebased = true;
    }
}

bool sound_stream_playing() {
    return state().stream_state == kStreamPlaying;
}

unsigned sound_stream_state() {
    return state().stream_state;
}

uint32_t sound_stream_volume() {
    return state().stream_volume;
}

const char *sound_stream_track() {
    return state().stream_track.c_str();
}

uint64_t sound_stream_epoch() {
    return state().stream_epoch;
}

const uint8_t *sound_spu_ram() {
    return spu_memory().data();
}

std::span<uint8_t> sound_spu_memory() {
    return spu_memory().bytes();
}

const SoundVoiceState &sound_voice(unsigned core, unsigned voice) {
    static const SoundVoiceState kEmpty{};
    return (core < kCores && voice < kVoices) ? state().voices[core][voice] : kEmpty;
}

void sound_voice_ended(unsigned core, unsigned voice) {
    if (core >= kCores || voice >= kVoices) {
        return;
    }
    state().voices[core][voice].active = false;
}

void sound_log_state(const char *scene) {
    const State &g = state();
    if (scene == nullptr) {
        scene = "unknown";
    }
    if (g.stream_track.find("1027.MSC") != std::string::npos) {
        scene = "front-end";
    } else if (g.stream_track.find("1015.MSC") != std::string::npos) {
        scene = "1935-tomb";
    }
    size_t voices = 0;
    for (const auto &core : g.voices) {
        voices += static_cast<size_t>(std::ranges::count_if(core, &SoundVoiceState::active));
    }
    dfs_write_text(stderr, "sound: scene=%s voices=%zu stream=%s state=%u volume=0x%x\n", scene,
                   voices, g.stream_track.c_str(), g.stream_state, g.stream_volume);
}

void walk_sound(dfs::guest::StateIo &io) {
    using dfs::guest::fields;
    State &g = state();
    for (unsigned core = 0; core < kCores; ++core) {
        for (SoundVoiceState &v : g.voices[core]) {
            fields(io, v.voll, v.volr, v.pitch, v.adsr1, v.adsr2, v.ssa, v.active, v.key_on_seq,
                   v.key_off_seq, v.released);
        }
        fields(io, g.master[core].left, g.master[core].right);
    }
    fields(io, g.stream_volume, g.stream_epoch, g.stream_state);
    dfs::guest::walk_bytes(io, g.stream_track);
}
