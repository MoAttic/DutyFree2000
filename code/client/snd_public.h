// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_motech.h"
#include "sys/sys_state.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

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

/** The disc services the stream mixer uses to find and read a track. */
struct AudioDisc {
    bool (*find)(const char *path, uint32_t *size, uint32_t *sector);
    uint32_t (*read)(uint32_t sector, uint32_t count, uint8_t *dst);
};
/** Starts the mixer on a disc and arranges for host audio to close at exit. */
void audio_init(AudioDisc disc = {});
/** The cvar with the volume of the effects, from zero to one, beside the two that MoTech names. */
inline constexpr const char *kSfxVolumeCvar = "s_sfxvolume";
/**
 * Creates the MoTech mixer and returns its table, the Audio plugin of the engine. The mixer adds
 * the volume cvars to the registry and reads them at every mix. Without a registry every volume
 * stays at one. The registry must outlive the last mix.
 */
const MoTechAudioApi &audio_plugin(MoTechCvarRegistry *cvars);

/** Running totals of what the mixer rendered, for the stats report and the tests. */
struct AudioStats {
    uint64_t frames = 0;
    uint64_t spu2_nonzero_frames = 0;
    uint64_t stream_nonzero_frames = 0;
    uint64_t mixed_nonzero_frames = 0;
    int32_t spu2_peak = 0;
    int32_t stream_peak = 0;
    int32_t mixed_peak = 0;
    double spu2_sum_sq = 0.0;
    double stream_sum_sq = 0.0;
    double mixed_sum_sq = 0.0;
    uint64_t host_frames_queued = 0;
    uint64_t host_frames_played = 0;
    uint64_t host_underruns = 0;
    bool host_open = false;
};

/**
 * Decodes one 16 byte PS2 SPU2 ADPCM block into 28 signed 16 bit samples and returns the block's
 * flag byte.
 */
uint8_t audio_decode_adpcm_block(const uint8_t *blk, int16_t out[28], int32_t &hist1,
                                 int32_t &hist2);

/** Clears the voices, the stream, the counters and the ring but keeps the host device open. */
void audio_reset();
/** Closes the host device and finishes the dump file. */
void audio_shutdown();
/** Renders the frames one guest tick owes and queues them for the device. A tick that is stepped
 *  again is not heard, but its voices still move. */
void audio_vblank(bool heard = true);
/** Sets the guest field period the tick cadence follows. Zero is ignored. */
void audio_set_vblank_ns(uint64_t ns);
/** The guest field period in nanoseconds. */
uint64_t audio_vblank_ns();
/** Opens the host device unless the diagnostics ask for headless. True when it is open. */
bool audio_host_open();
/** True while the host device is open. */
bool audio_host_is_open();
/** Renders frames of stereo into out_stereo, or only advances the mixer when it is null. */
void audio_render_frames(int16_t *out_stereo, size_t frames);
/** Prints the mixer counters to stderr under a tag. */
void audio_log_stats(const char *tag = "stats");
/** The registers and voices of the sound chip and the music track, without its memory. */
void walk_sound(dfs::guest::StateIo &io);
/** Where the mixer stands in every voice and in the music, which the guest sees through ENDX. */
void walk_mixer(dfs::guest::StateIo &io);
/** The running totals. */
const AudioStats &audio_stats();
