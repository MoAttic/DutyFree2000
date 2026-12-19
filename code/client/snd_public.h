// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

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

// Process decoded commands synchronously in submission order.
void sound_reset();
void sound_spu_reset();
void sound_command(uint16_t command, uint16_t reg, uint32_t value);
struct SoundCommand {
    uint16_t type, reg;
    uint32_t value;
};

// Drain the producer in order before RPC completion. No second queue or allocation.
template <class Read> void sound_batch(uint32_t count, Read read) {
    for (uint32_t i = 0; i < count; ++i) {
        SoundCommand entry{};
        if (read(i, entry))
            sound_command(entry.type, entry.reg, entry.value);
    }
}
uint32_t sound_switch(uint16_t reg);
void sound_set_attr(uint16_t reg, uint32_t value);
uint32_t sound_attr(uint16_t reg);
using SoundEffect = std::array<uint8_t, 64>;
void sound_set_effect(unsigned core, const SoundEffect &effect);
const SoundEffect &sound_effect(unsigned core);
void sound_transfer(uint32_t address, uint32_t size);
void sound_transfer_size(uint32_t size);
void sound_track(const char *track);
void sound_play(bool playing);
bool sound_volume(uint32_t value);
uint32_t sound_advance();
void sound_spu_write(uint32_t spu_addr, const void *src, uint32_t size);
void sound_log_state(const char *scene);
uint32_t sound_voice_keys(unsigned core);
uint32_t sound_voice_endx(unsigned core);
uint32_t sound_register(unsigned core, unsigned reg);
uint32_t sound_spu_address();
bool sound_stream_playing();
unsigned sound_stream_state();
uint32_t sound_stream_volume();
const char *sound_stream_track();
uint64_t sound_stream_epoch();
const uint8_t *sound_spu_ram();
const SoundVoiceState &sound_voice(unsigned core, unsigned voice);
void sound_voice_ended(unsigned core, unsigned voice);
void sound_core_master_volume(unsigned core, int16_t &left, int16_t &right);

struct AudioDisc {
    bool (*find)(const char *path, uint32_t *size, uint32_t *sector);
    uint32_t (*read)(uint32_t sector, uint32_t count, uint8_t *dst);
};
void audio_init(AudioDisc disc = {});
void audio_host_volume(int master, int music, int sfx);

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

// Decodes one 16-byte PS2 SPU2 ADPCM block into 28 signed 16-bit samples. Returns the block's flag
// byte.
uint8_t audio_decode_adpcm_block(const uint8_t *blk, int16_t out[28], int32_t &hist1,
                                 int32_t &hist2);

void audio_reset();
void audio_shutdown();
void audio_vblank();
void audio_set_vblank_ns(uint64_t ns);
uint64_t audio_vblank_ns();
bool audio_host_open();
bool audio_host_is_open();
void audio_render_frames(int16_t *out_stereo, size_t frames);
void audio_log_stats(const char *tag = "stats");
const AudioStats &audio_stats();
