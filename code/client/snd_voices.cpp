// SPDX-License-Identifier: GPL-3.0-or-later
// The SPU2 register file, voice table, SPU RAM and stream track state the guest drives, and where
// every voice and the music stand on the guest tick clock. That position is saved state.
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
constexpr size_t kRegisterSlots = 0x2000;
constexpr uint32_t kRegisterMask = 0x3ffe;
constexpr uint32_t kRegisterLimit = 0x4000;
using dfs::client::kSpuAddrMask;
constexpr uint16_t kCommandSwitch = 2;
constexpr uint16_t kRegKeyOn = 0x1500;
constexpr uint16_t kRegKeyOff = 0x1600;
constexpr uint16_t kRegEndx = 0x1700;
constexpr uint16_t kRegSwitchMask = 0xfffe;
constexpr uint32_t kRegMasterLeft = 0x0980u;
constexpr uint32_t kRegMasterRight = 0x0a80u;
constexpr uint32_t kStreamStepTicks = 20480;
constexpr uint32_t kStreamVolumeDefault = 0x3fff3fffu;
constexpr uint32_t kRegisterRecordMask = 0xf8c0;
constexpr uint32_t kAddressRecordMask = 0xf0c0;
constexpr uint32_t kAddressRecordBase = 0x2040;
constexpr unsigned kVoiceMask = 31;
constexpr unsigned kEffectBytes = kEffectBlockBytes;
constexpr uint32_t kRecordFieldShift = 8;
constexpr uint32_t kVoiceFieldMask = 7u;
constexpr uint32_t kAddressFieldMask = 15u;
constexpr uint32_t kFieldAdsr1 = 3;
constexpr uint32_t kFieldAdsr2 = 4;
constexpr uint32_t kVoiceRegisterBase = 0x0000u;
constexpr uint32_t kMasterVolumeMask = 0x7fffu;

/** Everything the SPU2 model remembers between guest commands. */
struct State {
    std::array<std::array<uint32_t, kRegisterSlots>, kCores> regs{};
    std::array<std::array<uint32_t, kRegisterSlots>, kCores> core_attr{};
    std::array<std::array<uint8_t, kEffectBytes>, kCores> eff_attr{};
    std::array<std::array<SoundVoiceState, kVoices>, kCores> voices{};
    std::array<uint32_t, kCores> key_on{}, key_off{}, endx{};
    uint32_t spu_addr = 0, transfer_size = 0;
    uint32_t stream_volume = kStreamVolumeDefault;
    uint32_t stream_position = 0;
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

/** The slot of a register in the per core register table. */
size_t register_slot(uint32_t reg) {
    return (reg & kRegisterMask) >> 1;
}

/** Starts the voices in the mask: marks them active and counts a key on for the mixer. */
void set_key_on(unsigned core, uint32_t mask) {
    State &g = state();
    g.key_on[core] |= mask;
    g.key_off[core] &= ~mask;
    g.endx[core] &= ~mask;
    for (unsigned v = 0; v < kVoices; ++v) {
        if ((mask & (1u << v)) != 0u) {
            SoundVoiceState &vs = g.voices[core][v];
            vs.active = true;
            vs.released = false;
            ++vs.key_on_seq;
        }
    }
}

/** Releases the voices in the mask: marks them idle and counts a key off for the mixer. */
void set_key_off(unsigned core, uint32_t mask) {
    State &g = state();
    g.key_off[core] |= mask;
    g.key_on[core] &= ~mask;
    for (unsigned v = 0; v < kVoices; ++v) {
        if ((mask & (1u << v)) != 0u) {
            SoundVoiceState &vs = g.voices[core][v];
            vs.active = false;
            vs.released = true;
            ++vs.key_off_seq;
        }
    }
}

/** Stores a write to the volume, pitch or envelope register that a record offset names. */
void write_voice_register(SoundVoiceState &vs, uint32_t reg, uint32_t value) {
    const auto half = static_cast<uint16_t>(value);
    switch ((reg >> kRecordFieldShift) & kVoiceFieldMask) {
    case 0:
        vs.voll = half;
        break;
    case 1:
        vs.volr = half;
        break;
    case 2:
        vs.pitch = half;
        break;
    case kFieldAdsr1:
        vs.adsr1 = half;
        break;
    case kFieldAdsr2:
        vs.adsr2 = half;
        break;
    default:
        break;
    }
}

/** Stores a write to the start or loop address of a voice. */
void write_voice_address(SoundVoiceState &vs, uint32_t reg, uint32_t value) {
    switch ((reg >> kRecordFieldShift) & kAddressFieldMask) {
    case 0:
        vs.ssa = value & kSpuAddrMask;
        break;
    case 1:
        vs.lsa = value & kSpuAddrMask;
        vs.lsa_set = true;
        break;
    default:
        break;
    }
}

/** Stores a register write, and routes it to the voice it addresses when it is a voice register. */
void apply_reg_write(uint32_t reg, uint32_t value) {
    State &g = state();
    const unsigned core = reg & 1u;
    g.regs[core][register_slot(reg)] = value;
    const unsigned voice = (reg >> 1) & kVoiceMask;
    if (voice >= kVoices) {
        return;
    }
    SoundVoiceState &vs = g.voices[core][voice];
    if ((reg & kRegisterRecordMask) == kVoiceRegisterBase) {
        write_voice_register(vs, reg, value);
    } else if ((reg & kAddressRecordMask) == kAddressRecordBase) {
        write_voice_address(vs, reg, value);
    }
}

/** Sign extends the 15 bit master volume of a register to 16 bits. */
int16_t master_volume_value(uint32_t reg_value) {
    return static_cast<int16_t>(static_cast<int16_t>((reg_value & kMasterVolumeMask) << 1) >> 1);
}

/** Clears SPU RAM here and on the audio thread. */
void clear_spu_memory() {
    std::ranges::fill(spu_memory().bytes(), uint8_t{0});
    audio_upload(0, nullptr, kSpuRamBytes);
}

/** Moves one voice on the tick clock by the frames of a tick, raising ENDX where it ends. */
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
    g.regs = {};
    g.core_attr = {};
    g.eff_attr = {};
    g.voices = {};
    g.key_on = {};
    g.key_off = {};
    g.endx = {};
    g.spu_addr = 0;
    g.transfer_size = 0;
    clear_spu_memory();
}

void sound_command(uint16_t command, uint16_t reg, uint32_t value) {
    if (command != kCommandSwitch) {
        apply_reg_write(reg, value);
        return;
    }
    const unsigned core = reg & 1u;
    state().regs[core][register_slot(reg)] = value;
    if ((reg & kRegSwitchMask) == kRegKeyOn) {
        set_key_on(core, value);
    }
    if ((reg & kRegSwitchMask) == kRegKeyOff) {
        set_key_off(core, value);
    }
}

uint32_t sound_switch(uint16_t reg) {
    const State &g = state();
    const unsigned core = reg & 1u;
    switch (reg & kRegSwitchMask) {
    case kRegKeyOn:
        return g.key_on[core];
    case kRegKeyOff:
        return g.key_off[core];
    case kRegEndx:
        return g.endx[core];
    default:
        return sound_register(core, reg & kRegisterMask);
    }
}

void sound_set_attr(uint16_t reg, uint32_t value) {
    state().core_attr[reg & 1u][register_slot(reg)] = value;
}

uint32_t sound_attr(uint16_t reg) {
    return state().core_attr[reg & 1u][register_slot(reg)];
}

void sound_set_effect(unsigned core, const SoundEffect &effect) {
    state().eff_attr.at(core) = effect;
}

const SoundEffect &sound_effect(unsigned core) {
    return state().eff_attr.at(core);
}

void sound_transfer(uint32_t address, uint32_t size) {
    state().spu_addr = address + size;
    state().transfer_size = size;
}

void sound_transfer_size(uint32_t size) {
    state().transfer_size = size;
}

void sound_track(const char *track) {
    State &g = state();
    if (track != nullptr) {
        g.stream_track = track;
    }
    g.stream_position = 0;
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

uint32_t sound_advance() {
    if (!sound_stream_playing()) {
        return 0;
    }
    ++state().stream_position;
    return kStreamStepTicks;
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

uint32_t sound_voice_keys(unsigned core) {
    return core < kCores ? state().key_on[core] : 0;
}

uint32_t sound_voice_endx(unsigned core) {
    return core < kCores ? state().endx[core] : 0;
}

uint32_t sound_register(unsigned core, unsigned reg) {
    return core < kCores && reg < kRegisterLimit ? state().regs[core][register_slot(reg)] : 0;
}

uint32_t sound_spu_address() {
    return state().spu_addr;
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
    State &g = state();
    g.endx[core] |= (1u << voice);
    g.key_on[core] &= ~(1u << voice);
    g.voices[core][voice].active = false;
}

void sound_core_master_volume(unsigned core, int16_t &left, int16_t &right) {
    if (core >= kCores) {
        left = 0;
        right = 0;
        return;
    }
    const State &g = state();
    left = master_volume_value(g.regs[core][register_slot(kRegMasterLeft)]);
    right = master_volume_value(g.regs[core][register_slot(kRegMasterRight)]);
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
    const unsigned voices = static_cast<unsigned>(__builtin_popcount(g.key_on[0])) +
                            static_cast<unsigned>(__builtin_popcount(g.key_on[1]));
    dfs_write_text(stderr,
                   "sound: scene=%s voices=%u spu_addr=0x%x transfer=%u stream=%s state=%u "
                   "volume=0x%x position=%u\n",
                   scene, voices, g.spu_addr, g.transfer_size, g.stream_track.c_str(),
                   g.stream_state, g.stream_volume, g.stream_position);
}

void walk_sound(dfs::guest::StateIo &io) {
    using dfs::guest::fields;
    State &g = state();
    for (unsigned core = 0; core < kCores; ++core) {
        io.raw(g.regs[core]);
        io.raw(g.core_attr[core]);
        io.block(g.eff_attr[core]);
        for (SoundVoiceState &v : g.voices[core]) {
            fields(io, v.voll, v.volr, v.pitch, v.adsr1, v.adsr2, v.ssa, v.lsa, v.lsa_set, v.active,
                   v.key_on_seq, v.key_off_seq, v.released);
        }
        fields(io, g.key_on[core], g.key_off[core], g.endx[core]);
    }
    fields(io, g.spu_addr, g.transfer_size, g.stream_volume, g.stream_position, g.stream_epoch,
           g.stream_state);
    dfs::guest::walk_bytes(io, g.stream_track);
}
