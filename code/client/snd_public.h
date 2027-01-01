// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "snd_clock.h"
#include "sys/sys_motech.h"
#include "sys/sys_state.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

/** The rate the sound is mixed and played at. */
inline constexpr uint32_t kAudioRateHz = 48000;
/** The sound chip has two cores of voices. */
inline constexpr unsigned kSoundCores = 2;
/** The voices of one core. */
inline constexpr unsigned kSoundVoices = 24;
/** The bytes of SPU RAM. */
inline constexpr size_t kSpuRamBytes = 2u << 20;
/** The guest field period of an NTSC console in nanoseconds. */
inline constexpr uint64_t kDefaultVblankNs = dfs::client::TickCadence::kNtscFieldNs;
/** A stream file shorter than this holds no music. */
inline constexpr uint32_t kStreamMinBytes = 32u;
/** The states of the stream as the guest sets them. */
inline constexpr unsigned kStreamStopped = 0;
inline constexpr unsigned kStreamPaused = 1;
inline constexpr unsigned kStreamPlaying = 2;

/** The registers of one SPU2 voice the guest wrote, plus the key on and key off event counters. */
struct SoundVoiceState {
    uint16_t voll = 0;
    uint16_t volr = 0;
    uint16_t pitch = 0;
    uint16_t adsr1 = 0;
    uint16_t adsr2 = 0;
    uint32_t ssa = 0;
    uint32_t lsa = 0;
    bool lsa_set = false;
    bool active = false;
    uint64_t key_on_seq = 0;
    uint64_t key_off_seq = 0;
    /** True when the last key event was a key off, which the two counters alone do not say. */
    bool released = false;
};

/** Clears all sound state, as a fresh boot has it. */
void sound_reset();
/** Clears the SPU2 registers, voices and RAM but keeps the stream track and volume. */
void sound_spu_reset();
/** Applies one decoded command in submission order. Type 2 is a switch, others write a register. */
void sound_command(uint16_t command, uint16_t reg, uint32_t value);
/** One decoded command as the guest queued it. */
struct SoundCommand {
    uint16_t type, reg;
    uint32_t value;
};

/** Drains the producer in order before RPC completion. No second queue or allocation. */
template <class Read> void sound_batch(uint32_t count, Read read) {
    for (uint32_t i = 0; i < count; ++i) {
        SoundCommand entry{};
        if (read(i, entry)) {
            sound_command(entry.type, entry.reg, entry.value);
        }
    }
}
/** Reads the key on, key off or end of sample switch of a core, or a plain register. */
uint32_t sound_switch(uint16_t reg);
/** Stores a core attribute register. */
void sound_set_attr(uint16_t reg, uint32_t value);
/** Reads a core attribute register. */
uint32_t sound_attr(uint16_t reg);
/** How many bytes one core's effect block holds. */
inline constexpr size_t kEffectBlockBytes = 64;
/** The effect block of one core. */
using SoundEffect = std::array<uint8_t, kEffectBlockBytes>;
/** Stores the effect block of a core. Fails fast on a core that does not exist. */
void sound_set_effect(unsigned core, const SoundEffect &effect);
/** Reads the effect block of a core. Fails fast on a core that does not exist. */
const SoundEffect &sound_effect(unsigned core);
/** Records a DMA into SPU RAM: the address after it and its size. */
void sound_transfer(uint32_t address, uint32_t size);
/** Records the size of the transfer in flight. */
void sound_transfer_size(uint32_t size);
/** Selects the stream track, rewinds it, stops it and bumps the epoch so the mixer restarts. */
void sound_track(const char *track);
/** Plays or pauses the selected stream track. */
void sound_play(bool playing);
/** Sets the stream volume. False when it already held that value. */
bool sound_volume(uint32_t value);
/** Advances the stream one step and returns the guest ticks it spans, zero when not playing. */
uint32_t sound_advance();
/** Copies bytes into SPU RAM, wrapping at its end. */
void sound_spu_write(uint32_t spu_addr, const void *src, uint32_t size);
/** Prints the sound state under a scene name for the sound log. */
void sound_log_state(const char *scene);
/** The key on mask of a core, zero for a core that does not exist. */
uint32_t sound_voice_keys(unsigned core);
/** The end of sample mask of a core, zero for a core that does not exist. */
uint32_t sound_voice_endx(unsigned core);
/** The stored value of a core register, zero out of range. */
uint32_t sound_register(unsigned core, unsigned reg);
/** The SPU RAM address after the last transfer. */
uint32_t sound_spu_address();
/** True while the stream track plays. */
bool sound_stream_playing();
/** The stream state: zero stopped, one paused, two playing. */
unsigned sound_stream_state();
/** The stream volume register, left in the low half and right in the high half. */
uint32_t sound_stream_volume();
/** The selected stream track name, empty when none. */
const char *sound_stream_track();
/** A counter that moves whenever the track selection changes. */
uint64_t sound_stream_epoch();
/** The SPU RAM the voices read their samples from. */
const uint8_t *sound_spu_ram();
/** The same memory for a saved state, which reads and replaces it as a whole. */
std::span<uint8_t> sound_spu_memory();
/** The registers of one voice. A voice that does not exist reads as an idle voice. */
const SoundVoiceState &sound_voice(unsigned core, unsigned voice);
/** Marks a voice as ended: sets its end flag and clears its key on bit. */
void sound_voice_ended(unsigned core, unsigned voice);
/** Reads the signed master volume of a core, zero for a core that does not exist. */
void sound_core_master_volume(unsigned core, int16_t &left, int16_t &right);

/** The disc services the stream mixer uses to find and read a track. Both may run on the thread
 *  that reads music ahead, while the guest reads the disc too. */
struct AudioDisc {
    bool (*find)(const char *path, uint32_t *size, uint32_t *sector);
    uint32_t (*read)(uint32_t sector, uint32_t count, uint8_t *dst);
};

/** The voices of both cores. */
using SoundCursors = std::array<std::array<dfs::client::VoiceCursor, kSoundVoices>, kSoundCores>;

/** Where the music stands on the tick clock. */
struct StreamCursor {
    uint64_t seen_epoch = 0;
    uint32_t disc_lsn = 0;
    uint32_t file_size = 0;
    /** The output frames the track has played. */
    uint64_t frames = 0;
    std::string track;
};

/** The sound on the guest tick clock: what a saved state keeps and what ENDX follows. */
struct SoundClock {
    SoundCursors voices{};
    StreamCursor stream{};
    dfs::client::TickCadence cadence =
        dfs::client::TickCadence::for_period_ns(kAudioRateHz, kDefaultVblankNs);
    uint64_t vblank_ns = kDefaultVblankNs;
    uint64_t vblank_count = 0;
    /** Set when the positions jumped, so the audio thread must take them up again. */
    bool rebased = true;
};

/** The one tick clock of the sound. */
SoundClock &sound_clock();
/** Puts the tick clock back to the start of a run. */
void sound_clock_reset();
/** Follows the guest's track selection, finding a new track on the disc, and the current one
 *  again after the positions jumped. */
void sound_clock_sync_stream(const AudioDisc &disc);
/** Moves every voice and the music by the frames one tick owes, raising ENDX where voices end. */
void sound_clock_run(size_t frames);
/** Hands bytes the guest wrote to SPU RAM to the audio thread. A null source writes zeros. */
void audio_upload(uint32_t spu_addr, const void *src, size_t size);
/** Starts the mixer on a disc and arranges for host audio to close at exit. */
void audio_init(AudioDisc disc = {});
/** The cvar of the Music switch: 0 silences the music and keeps its volume. */
inline constexpr const char *kMusicSwitchCvar = "s_music";
/** The cvar of the Sound switch: 0 silences effects and speech and keeps their volumes. */
inline constexpr const char *kSoundSwitchCvar = "s_sound";
/** The saved volumes and switches of the game, which all start at 1. */
inline constexpr std::array<const char *, 6> kAudioCvars = {
    MOTECH_CVAR_S_VOLUME,      MOTECH_CVAR_S_SFXVOLUME, MOTECH_CVAR_S_MUSICVOLUME,
    MOTECH_CVAR_S_VOICEVOLUME, kMusicSwitchCvar,        kSoundSwitchCvar};
/** Registers the volumes and switches at the defaults of the game. A second call keeps the values.
 *  Throws when the registry refuses one. */
void audio_declare_cvars(MoTechCvarRegistry *cvars);
/** Follows a device that was opened anew and lets the output ring size itself again. */
void audio_retune();
/**
 * Creates the MoTech mixer and returns its table, the Audio plugin of the engine. The mixer adds
 * the volume cvars to the registry and reads them at every mix. Without a registry every volume
 * stays at one. The registry must outlive the last mix.
 */
const MoTechAudioApi &audio_plugin(MoTechCvarRegistry *cvars);

/** A count for the left and the right channel. */
using ChannelCounts = std::array<uint64_t, 2>;

/** Running totals of what the mixer rendered, for the stats report and the tests. */
struct AudioStats {
    /** Samples past full scale on the SPU2, music and engine buses after their headroom. */
    std::array<ChannelCounts, dfs::client::kBusCount> bus_clipped{};
    /** Output samples that reached full scale. */
    ChannelCounts mix_clipped{};
    /** Samples of the sum past the ceiling, which the final limiter turned down. */
    uint64_t limiter_touches = 0;
    /** The loudest sample of the sum before the final limiter. */
    int32_t sum_peak = 0;
    /** Frames of silence the device played after the sound had started. */
    uint64_t silent_frames = 0;
    /** The longest run of silent frames. */
    uint64_t longest_hole_frames = 0;
    /** The lowest fill of the output ring while it played. */
    uint64_t lowest_fill_frames = 0;
    uint64_t frames = 0;
    uint64_t spu2_nonzero_frames = 0;
    uint64_t stream_nonzero_frames = 0;
    uint64_t mixed_nonzero_frames = 0;
    /** The loudest voice sum and music sample before the volumes and the headroom, so either may
     *  stand past full scale without a cut. */
    int32_t spu2_peak = 0;
    int32_t stream_peak = 0;
    /** The loudest output sample. */
    int32_t mixed_peak = 0;
    double spu2_sum_sq = 0.0;
    double stream_sum_sq = 0.0;
    double mixed_sum_sq = 0.0;
    uint64_t host_frames_queued = 0;
    uint64_t host_frames_played = 0;
    uint64_t host_underruns = 0;
    bool host_open = false;
};

/** Clears the voices, the stream, the counters and the ring but keeps the host device open. */
void audio_reset();
/** Closes the host device and finishes the dump file. */
void audio_shutdown();
/** Moves the sound by the frames one guest tick owes and tells the audio thread about the tick. A
 *  tick that is stepped again is not heard, but its voices still move. Without a device the call
 *  returns once the audio thread has rendered the tick, and only a headless or dumped run waits for
 *  a song to load. */
void audio_tick(bool heard = true);
/** Sets the guest field period the tick cadence follows. Zero is ignored. */
void audio_set_tick_ns(uint64_t ns);
/** The guest field period in nanoseconds. */
uint64_t audio_tick_ns();
/** A playback device of the host. */
struct AudioHostDevice {
    /** Asks for sound at a rate from a pull function. False when no device plays it yet. The
     *  request stays, so a later poll may find it answered. */
    bool (*open)(int rate, void (*pull)(int16_t *, size_t));
    /** Brings a lost device back where it can, and answers whether one plays now. */
    bool (*poll)();
};
/** Asks for the system device, or the given one, unless the diagnostics ask for headless. True when
 *  it plays. Every tick polls a device that was asked for, so one that is lost or that comes later
 *  is followed. */
bool audio_host_open(const AudioHostDevice *host = nullptr);
/** True while the host device plays. */
bool audio_host_is_open();
/** Waits until the audio thread has done all it can: it applied every due tick and filled the
 *  ring. */
void audio_sync();
/** Has the audio thread render frames of stereo into out_stereo, or only advance when it is null.
 *  Fails fast while a device is open and on more frames than a tick can hold. */
void audio_render_frames(int16_t *out_stereo, size_t frames);
/** Prints the mixer counters to stderr under a tag. */
void audio_log_stats(const char *tag = "stats");
/** The registers and voices of the sound chip and the music track, without its memory. */
void walk_sound(dfs::guest::StateIo &io);
/** Where the tick clock stands in every voice and in the music, which the guest sees as ENDX. */
void walk_mixer(dfs::guest::StateIo &io);
/** The running totals. */
const AudioStats &audio_stats();
