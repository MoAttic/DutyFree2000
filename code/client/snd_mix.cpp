// SPDX-License-Identifier: GPL-3.0-or-later
// The SPU2 voices and the STREAM .MSC music as two buses, which the MoTech mixer scales, sums and
// clips into the host sound, plus the WAV dump and the host audio ring.
#include "snd_clock.h"
#include "snd_public.h"
#include "snd_ring.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace {
AudioDisc disc{};

constexpr uint32_t kSampleRateHz = 48000;
constexpr uint64_t kVblankNs = 16683333ull;
constexpr uint32_t kStreamChunkPairBytes = 0x10000u;
constexpr uint32_t kDiscSectorBytes = 2048u;
constexpr uint32_t kStreamSectorsPerPair = kStreamChunkPairBytes / kDiscSectorBytes; // 32 sectors
constexpr size_t kRingCapacityFrames = 32768;
constexpr unsigned kCores = 2;
constexpr unsigned kVoicesPerCore = 24;
constexpr uint8_t kAdpcmSamples = 28;
constexpr uint32_t kAdpcmBlockBytes = 16;
constexpr uint32_t kSpuAddrMask = 0x1ffff0u;
constexpr uint32_t kPhaseOne = 4096u;
constexpr float kPhaseOneF = 4096.0f;
constexpr float kVolumeUnit = 16384.0f;
constexpr float kReleaseBaseSamples = 64.0f;
constexpr float kReleaseStepSamples = 256.0f;
constexpr float kAttackStepSamples = 4.0f;
constexpr uint32_t kStreamResampleNum = 147u; // 44100 over 48000 reduced
constexpr uint32_t kStreamResampleDen = 160u;
constexpr uint32_t kStreamMinBytes = 32u;
constexpr uint32_t kStatsTickInterval = 300u;
constexpr size_t kBusFrames = 1024;
constexpr uint32_t kChannels = 2;
constexpr size_t kBytesPerFrame = 4;
constexpr int32_t kSampleMax = 32767;
constexpr int32_t kSampleMin = -32768;
constexpr uint16_t kSweepFlag = 0x8000u;
constexpr uint16_t kLevelMask = 0x7fu;
constexpr float kLevelMax = 127.0f;
constexpr uint16_t kReleaseRateMask = 0x1fu;
constexpr uint32_t kHalfWordMask = 0xffffu;
constexpr unsigned kHalfWordBits = 16;
constexpr unsigned kBitsPerByte = 8;
constexpr size_t kWavWordBytes = 4;
constexpr size_t kWavTagBytes = 8;
constexpr uint8_t kNibbleMask = 0x0fu;
constexpr unsigned kNibbleBits = 4;
constexpr unsigned kNibbleSignBit = 8u;

/** The playback state of one SPU2 voice that the mixer tracks between frames. */
struct VoiceRuntime {
    bool playing = false;
    bool releasing = false;
    bool end_after_block = false;
    uint64_t seen_on_seq = 0;
    uint64_t seen_off_seq = 0;
    uint32_t cur_addr = 0;
    uint32_t next_addr = 0;
    uint32_t lsa = 0;
    int32_t hist1 = 0, hist2 = 0;
    int16_t prev_sample = 0;
    std::array<int16_t, kAdpcmSamples> decoded{};
    uint8_t sample_idx = kAdpcmSamples;
    uint32_t phase = 0;
    float env = 0.0f;
};

/** The decode and resample state of the streamed music track. */
struct StreamRuntime {
    uint64_t seen_epoch = 0;
    std::string active_track;
    uint32_t disc_lsn = 0;
    uint32_t file_size = 0;
    uint32_t pair_off = 0;
    uint32_t pair_half = 0;
    uint32_t block_in_half = 0;
    std::array<uint8_t, kStreamChunkPairBytes> pair_buf{};
    bool pair_loaded = false;
    int32_t hist1_l = 0, hist2_l = 0;
    int32_t hist1_r = 0, hist2_r = 0;
    std::array<int16_t, kAdpcmSamples> dec_l{}, dec_r{};
    uint8_t sample_idx = kAdpcmSamples;
    int16_t prev_l = 0, prev_r = 0;
    int16_t cur_l = 0, cur_r = 0;
    uint32_t resamp_num = 0;
    bool have_cur = false;
};

/** Frees a MoTech mixer. */
struct MixerDelete {
    /** Destroys the mixer with its voices. */
    void operator()(MoTechSoftMixer *mixer) const {
        motech_soft_mixer_destroy(mixer);
    }
};

/** The samples of one bus, as many frames as one block can hold. */
using BusSamples = std::array<int16_t, kBusFrames * kChannels>;

/** One input of the host mix: a looping MoTech voice over samples that every block refills. */
struct Bus {
    BusSamples samples{};
    MoTechPcm pcm{};
    int voice = 0;
};

/** The MoTech mixer with its two buses. Both voices read at the cursor, one frame per frame. */
struct HostMix {
    std::unique_ptr<MoTechSoftMixer, MixerDelete> mixer;
    const MoTechAudioApi *api = nullptr;
    const MoTechCvar *sfx_volume = nullptr;
    Bus spu, stream;
    size_t cursor = 0;
};

/** Everything the mixer owns: voices, stream, counters, WAV dump and the host ring. */
struct AudioState {
    HostMix host;
    std::array<std::array<VoiceRuntime, kVoicesPerCore>, kCores> voices{};
    StreamRuntime stream{};
    AudioStats stats{};
    uint64_t seg_frames = 0;
    uint64_t seg_spu2_nz = 0;
    uint64_t seg_stream_nz = 0;
    uint64_t seg_mixed_nz = 0;
    int32_t seg_spu2_peak = 0;
    int32_t seg_stream_peak = 0;
    dfs::client::TickCadence cadence =
        dfs::client::TickCadence::for_period_ns(kSampleRateHz, kVblankNs);
    uint64_t vblank_count = 0;
    uint64_t vblank_ns = kVblankNs;
    bool inited = false;
    bool atexit_registered = false;
    bool stats_logging = false;
    FILE *wav_file = nullptr;
    uint32_t wav_data_bytes = 0;
    std::mutex ring_mtx;
    dfs::client::AudioRing ring{kRingCapacityFrames};
};

/** The one mixer state, built on first use so its construction cannot throw during start up. */
AudioState &audio() {
    static AudioState state;
    return state;
}

/** One stereo pair of float levels in the units of 16 bit samples. */
struct StereoLevel {
    float left = 0.0f;
    float right = 0.0f;
};

/** The two cores' master volumes as gains, left then right per core. */
struct MasterGain {
    std::array<float, kCores> left{};
    std::array<float, kCores> right{};
};

/** Converts a 15 bit SPU2 volume register to a gain, honoring the sweep flag as a plain level. */
float s15_gain(uint16_t v) {
    if ((v & kSweepFlag) != 0u) {
        return static_cast<float>(v & kLevelMask) / kLevelMax;
    }
    const auto sv = static_cast<int16_t>(static_cast<int16_t>(v << 1) >> 1);
    return static_cast<float>(sv) / kVolumeUnit;
}

/** Writes bytes to the dump file and ignores a short write, since a dump is a debugging aid. */
void put_bytes(FILE *f, const void *data, size_t size) {
    (void)std::fwrite(data, 1, size, f);
}

/** Rewrites the 44 byte RIFF header of the dump for the data size so far. */
void write_wav_header(FILE *f, uint32_t data_bytes) {
    constexpr uint32_t riff_overhead = 36u;
    constexpr uint16_t channels = 2u;
    constexpr uint16_t bits = 16u;
    constexpr uint16_t block_align = channels * bits / 8u;
    constexpr uint16_t pcm = 1u;
    constexpr uint32_t fmt_size = 16u;
    constexpr uint32_t sample_rate = kSampleRateHz;
    constexpr uint32_t byte_rate = kSampleRateHz * block_align;
    const uint32_t riff_size = riff_overhead + data_bytes;
    (void)std::fseek(f, 0, SEEK_SET);
    put_bytes(f, "RIFF", kWavWordBytes);
    put_bytes(f, &riff_size, kWavWordBytes);
    put_bytes(f, "WAVEfmt ", kWavTagBytes);
    put_bytes(f, &fmt_size, kWavWordBytes);
    put_bytes(f, &pcm, 2);
    put_bytes(f, &channels, 2);
    put_bytes(f, &sample_rate, kWavWordBytes);
    put_bytes(f, &byte_rate, kWavWordBytes);
    put_bytes(f, &block_align, 2);
    put_bytes(f, &bits, 2);
    put_bytes(f, "data", kWavWordBytes);
    put_bytes(f, &data_bytes, kWavWordBytes);
}

/** Finishes the dump file with its final header and closes it. */
void close_wav() {
    AudioState &a = audio();
    if (a.wav_file == nullptr) {
        return;
    }
    write_wav_header(a.wav_file, a.wav_data_bytes);
    (void)std::fclose(a.wav_file);
    a.wav_file = nullptr;
    a.wav_data_bytes = 0;
}

/** Opens the dump file named by the diagnostics once, when one is named. */
void maybe_open_wav() {
    AudioState &a = audio();
    if (a.wav_file != nullptr) {
        return;
    }
    const std::string &path = dfs::sys::diagnostics().audio_dump;
    if (path.empty()) {
        return;
    }
    a.wav_file = std::fopen(path.c_str(), "wb");
    if (a.wav_file != nullptr) {
        a.wav_data_bytes = 0;
        write_wav_header(a.wav_file, 0);
    }
}

/** Arranges for the host audio to close at process exit, once. Fails fast when it cannot. */
void register_atexit() {
    AudioState &a = audio();
    if (a.atexit_registered) {
        return;
    }
    if (std::atexit(audio_shutdown) != 0) {
        std::abort();
    }
    a.atexit_registered = true;
}

/** The device callback: fills the block from the ring and records the counters. */
void pull_audio(int16_t *dst, size_t want_frames) {
    AudioState &a = audio();
    const std::lock_guard<std::mutex> lock(a.ring_mtx);
    a.stats.host_frames_played += a.ring.pull(dst, want_frames);
    a.stats.host_underruns = a.ring.underruns();
}

/** Queues rendered stereo frames for the device while it is open. */
void push_host_frames(const int16_t *stereo, size_t frames) {
    AudioState &a = audio();
    if (!a.stats.host_open || frames == 0) {
        return;
    }
    const std::lock_guard<std::mutex> lock(a.ring_mtx);
    a.ring.push(stereo, frames);
    a.stats.host_frames_queued += frames;
}

/** Decodes the ADPCM block a voice points at and moves it to the next block or the loop point. */
void decode_voice_block(VoiceRuntime &rt, const uint8_t *spu_ram) {
    constexpr uint8_t flag_loop_start = 4u;
    constexpr uint8_t flag_end = 1u;
    constexpr uint8_t flag_repeat = 2u;
    const uint32_t addr = rt.cur_addr & kSpuAddrMask;
    const uint8_t flags =
        audio_decode_adpcm_block(spu_ram + addr, rt.decoded.data(), rt.hist1, rt.hist2);
    if ((flags & flag_loop_start) != 0u) {
        rt.lsa = addr;
    }
    rt.next_addr = (addr + kAdpcmBlockBytes) & kSpuAddrMask;
    rt.end_after_block = false;
    if ((flags & flag_end) != 0u) {
        if ((flags & flag_repeat) != 0u) {
            rt.next_addr = rt.lsa & kSpuAddrMask;
        } else {
            rt.end_after_block = true;
        }
    }
    rt.sample_idx = 0;
}

/** Zeroes the decoder history of the stream, as a rewind or a new track needs. */
void reset_stream_history(StreamRuntime &st) {
    st.hist1_l = st.hist2_l = st.hist1_r = st.hist2_r = 0;
}

/** Sizes the next half pair of the stream from the bytes left, wrapping to the start when empty. */
bool size_stream_pair(StreamRuntime &st) {
    constexpr uint32_t min_half_bytes = 16u;
    constexpr uint32_t block_mask = ~15u;
    if (st.pair_off >= st.file_size) {
        st.pair_off = 0;
        reset_stream_history(st);
    }
    uint32_t avail = std::min<uint32_t>(kStreamChunkPairBytes, st.file_size - st.pair_off);
    st.pair_half = (avail / 2u) & block_mask;
    if (st.pair_half < min_half_bytes) {
        st.pair_off = 0;
        reset_stream_history(st);
        avail = std::min<uint32_t>(kStreamChunkPairBytes, st.file_size);
        st.pair_half = (avail / 2u) & block_mask;
        if (st.pair_half < min_half_bytes) {
            return false;
        }
    }
    return true;
}

/** Reads the next left and right pair of stream sectors from the disc into the pair buffer. */
bool load_stream_pair(StreamRuntime &st) {
    if (st.file_size < kStreamMinBytes || !size_stream_pair(st)) {
        return false;
    }
    const uint32_t sector_off = st.pair_off / kDiscSectorBytes;
    const uint32_t need_sectors = (st.pair_half * 2u + kDiscSectorBytes - 1u) / kDiscSectorBytes;
    const auto count = std::min(need_sectors, kStreamSectorsPerPair);
    if (disc.read == nullptr ||
        disc.read(st.disc_lsn + sector_off, count, st.pair_buf.data()) != count) {
        return false;
    }
    st.block_in_half = 0;
    st.pair_loaded = true;
    return true;
}

/** Decodes the next left and right ADPCM block of the stream into its sample buffers. */
void decode_stream_blocks(StreamRuntime &st) {
    const uint32_t off_l = st.block_in_half * kAdpcmBlockBytes;
    const uint32_t off_r = st.pair_half + off_l;
    audio_decode_adpcm_block(st.pair_buf.data() + off_l, st.dec_l.data(), st.hist1_l, st.hist2_l);
    audio_decode_adpcm_block(st.pair_buf.data() + off_r, st.dec_r.data(), st.hist1_r, st.hist2_r);
    ++st.block_in_half;
    st.sample_idx = 0;
}

/** Produces the next 44.1 kHz stereo sample of the stream. False when the track cannot continue. */
bool stream_next_44k_frame(StreamRuntime &st, int16_t &out_l, int16_t &out_r) {
    if (st.sample_idx >= kAdpcmSamples) {
        if (!st.pair_loaded || st.block_in_half * kAdpcmBlockBytes >= st.pair_half) {
            if (st.pair_loaded) {
                st.pair_off += st.pair_half * 2u;
            }
            if (!load_stream_pair(st)) {
                return false;
            }
        }
        decode_stream_blocks(st);
    }
    out_l = st.dec_l[st.sample_idx];
    out_r = st.dec_r[st.sample_idx];
    ++st.sample_idx;
    return true;
}

/** Clears the per segment counters that a track change restarts. */
void reset_segment_counters(AudioState &a) {
    a.seg_frames = 0;
    a.seg_spu2_nz = 0;
    a.seg_stream_nz = 0;
    a.seg_mixed_nz = 0;
    a.seg_spu2_peak = 0;
    a.seg_stream_peak = 0;
}

/** Returns the stream to its start with no file selected. */
void reset_stream_position(StreamRuntime &st) {
    st.disc_lsn = 0;
    st.file_size = 0;
    st.pair_off = 0;
    st.pair_half = 0;
    st.block_in_half = 0;
    st.pair_loaded = false;
    reset_stream_history(st);
    st.sample_idx = kAdpcmSamples;
    st.prev_l = st.prev_r = st.cur_l = st.cur_r = 0;
    st.resamp_num = 0;
    st.have_cur = false;
}

/** Follows the guest's track selection: when the epoch moved, restart on the new track. */
void sync_stream_source() {
    AudioState &a = audio();
    StreamRuntime &st = a.stream;
    const uint64_t epoch = sound_stream_epoch();
    if (epoch == st.seen_epoch) {
        return;
    }
    if (a.stats_logging && !st.active_track.empty()) {
        audio_log_stats("track-switch");
    }
    reset_segment_counters(a);
    st.seen_epoch = epoch;
    st.active_track = sound_stream_track();
    reset_stream_position(st);
    if (st.active_track.empty()) {
        return;
    }
    uint32_t size = 0;
    uint32_t lsn = 0;
    if (disc.find != nullptr && disc.find(st.active_track.c_str(), &size, &lsn)) {
        st.disc_lsn = lsn;
        st.file_size = size;
    }
}

/** The attack rate field of a voice's first ADSR register. */
uint8_t attack_rate(const SoundVoiceState &vs) {
    return static_cast<uint8_t>((vs.adsr1 >> kBitsPerByte) & kLevelMask);
}

/** Starts a voice over on a new key on: the address, the history and the envelope reset. */
void key_on_voice(VoiceRuntime &rt, const SoundVoiceState &vs) {
    rt.seen_on_seq = vs.key_on_seq;
    rt.seen_off_seq = vs.key_off_seq;
    rt.cur_addr = vs.ssa & kSpuAddrMask;
    rt.lsa = vs.lsa_set ? (vs.lsa & kSpuAddrMask) : rt.cur_addr;
    rt.hist1 = 0;
    rt.hist2 = 0;
    rt.prev_sample = 0;
    rt.sample_idx = kAdpcmSamples;
    rt.phase = 0;
    rt.end_after_block = false;
    rt.playing = true;
    rt.releasing = false;
    rt.env = (attack_rate(vs) == 0u) ? 1.0f : 0.0f;
}

/** Picks up the guest's key on and key off requests for every voice before a block renders. */
void sync_voices() {
    for (unsigned c = 0; c < kCores; ++c) {
        for (unsigned v = 0; v < kVoicesPerCore; ++v) {
            const SoundVoiceState &vs = sound_voice(c, v);
            VoiceRuntime &rt = audio().voices[c][v];
            if (vs.key_on_seq != rt.seen_on_seq) {
                key_on_voice(rt, vs);
            } else if (vs.key_off_seq != rt.seen_off_seq) {
                rt.seen_off_seq = vs.key_off_seq;
                if (rt.playing) {
                    rt.releasing = true;
                }
            }
        }
    }
}

/** Moves a voice's envelope one sample. False when the release finished and the voice stopped. */
bool step_envelope(VoiceRuntime &rt, const SoundVoiceState &vs) {
    if (rt.releasing) {
        const auto rate = static_cast<float>(vs.adsr2 & kReleaseRateMask);
        rt.env -= 1.0f / (kReleaseBaseSamples + rate * kReleaseStepSamples);
        if (rt.env <= 0.0f) {
            rt.env = 0.0f;
            rt.playing = false;
            rt.releasing = false;
            return false;
        }
    } else if (rt.env < 1.0f) {
        const float attack =
            std::max(1.0f, static_cast<float>(attack_rate(vs)) * kAttackStepSamples);
        rt.env = std::min(1.0f, rt.env + 1.0f / attack);
    }
    return true;
}

/** Advances a voice's sample position by its pitch, decoding the next block when one runs out. */
void advance_voice_position(VoiceRuntime &rt, unsigned core, unsigned voice,
                            const uint8_t *spu_ram) {
    rt.phase += sound_voice(core, voice).pitch;
    while (rt.phase >= kPhaseOne) {
        rt.phase -= kPhaseOne;
        rt.prev_sample = rt.decoded[rt.sample_idx];
        ++rt.sample_idx;
        if (rt.sample_idx < kAdpcmSamples) {
            continue;
        }
        if (rt.end_after_block) {
            rt.playing = false;
            rt.releasing = false;
            sound_voice_ended(core, voice);
            return;
        }
        rt.cur_addr = rt.next_addr;
        if (rt.phase >= kPhaseOne) {
            decode_voice_block(rt, spu_ram);
        }
    }
}

/** Renders one output frame of one voice at the master gains. Silence for a stopped voice. */
StereoLevel mix_voice(unsigned core, unsigned voice, const uint8_t *spu_ram,
                      const MasterGain &master) {
    VoiceRuntime &rt = audio().voices[core][voice];
    const SoundVoiceState &vs = sound_voice(core, voice);
    if (!rt.playing || !step_envelope(rt, vs) || vs.pitch == 0u) {
        return {};
    }
    if (rt.sample_idx >= kAdpcmSamples) {
        decode_voice_block(rt, spu_ram);
    }
    const auto next = static_cast<float>(rt.decoded[rt.sample_idx]);
    const auto prev = static_cast<float>(rt.prev_sample);
    const float s = prev + (next - prev) * (static_cast<float>(rt.phase) / kPhaseOneF);
    const StereoLevel out{s * s15_gain(vs.voll) * master.left[core] * rt.env,
                          s * s15_gain(vs.volr) * master.right[core] * rt.env};
    advance_voice_position(rt, core, voice, spu_ram);
    return out;
}

/** Sums every SPU2 voice for one output frame. */
StereoLevel mix_spu(const uint8_t *spu_ram, const MasterGain &master) {
    StereoLevel sum;
    for (unsigned c = 0; c < kCores; ++c) {
        for (unsigned v = 0; v < kVoicesPerCore; ++v) {
            const StereoLevel one = mix_voice(c, v, spu_ram, master);
            sum.left += one.left;
            sum.right += one.right;
        }
    }
    return sum;
}

/** Reads the cores' master volume registers as gains. */
MasterGain read_master_gain() {
    MasterGain gain;
    for (unsigned c = 0; c < kCores; ++c) {
        int16_t left = 0;
        int16_t right = 0;
        sound_core_master_volume(c, left, right);
        gain.left[c] = static_cast<float>(left) / kVolumeUnit;
        gain.right[c] = static_cast<float>(right) / kVolumeUnit;
    }
    return gain;
}

/** Fetches the first sample of the stream after a start or an underrun. */
void prime_stream(StreamRuntime &st) {
    if (st.have_cur || !stream_next_44k_frame(st, st.cur_l, st.cur_r)) {
        return;
    }
    st.prev_l = st.cur_l;
    st.prev_r = st.cur_r;
    st.have_cur = true;
}

/** Linear blend of two stream samples at a fraction of the way from prev to cur. */
float blend(int16_t prev, int16_t cur, float frac) {
    const auto p = static_cast<float>(prev);
    return p + (static_cast<float>(cur) - p) * frac;
}

/** Moves the 44.1 kHz resampler on one output frame, pulling source samples as it crosses them. */
void advance_stream_resampler(StreamRuntime &st) {
    st.resamp_num += kStreamResampleNum;
    while (st.resamp_num >= kStreamResampleDen) {
        st.resamp_num -= kStreamResampleDen;
        st.prev_l = st.cur_l;
        st.prev_r = st.cur_r;
        if (!stream_next_44k_frame(st, st.cur_l, st.cur_r)) {
            st.cur_l = 0;
            st.cur_r = 0;
            return;
        }
    }
}

/** Renders one output frame of the stream music at its gains. Silence when it is not playing. */
StereoLevel mix_stream(StreamRuntime &st, const StereoLevel &gain) {
    prime_stream(st);
    if (!st.have_cur) {
        return {};
    }
    const float frac = static_cast<float>(st.resamp_num) / static_cast<float>(kStreamResampleDen);
    const StereoLevel out{blend(st.prev_l, st.cur_l, frac) * gain.left,
                          blend(st.prev_r, st.cur_r, frac) * gain.right};
    advance_stream_resampler(st);
    return out;
}

/** Stores a level as one stereo frame of a bus, which clips like the output of the sound chip. */
void store_frame(const StereoLevel &level, int16_t *frame) {
    const auto sample = [](float v) {
        return static_cast<int16_t>(std::clamp<long>(std::lround(v), kSampleMin, kSampleMax));
    };
    frame[0] = sample(level.left);
    frame[1] = sample(level.right);
}

/** The louder of the two channels of a frame. */
int32_t peak_of(const int16_t *frame) {
    return std::max(std::abs(int32_t(frame[0])), std::abs(int32_t(frame[1])));
}

/** Half the sum of the squares of the two channels, the power the RMS report averages. */
double power_of(const int16_t *frame) {
    const double left = frame[0];
    const double right = frame[1];
    return 0.5 * (left * left + right * right);
}

/** Counts one rendered frame into the totals and the segment counters of the stats report. */
void account_frame(const int16_t *spu, const int16_t *str, const int16_t *mix) {
    AudioState &a = audio();
    AudioStats &s = a.stats;
    const int32_t spu_peak = peak_of(spu);
    const int32_t str_peak = peak_of(str);
    const int32_t mix_peak = peak_of(mix);
    ++s.frames;
    ++a.seg_frames;
    if (spu_peak > 0) {
        ++s.spu2_nonzero_frames;
        ++a.seg_spu2_nz;
    }
    if (str_peak > 0) {
        ++s.stream_nonzero_frames;
        ++a.seg_stream_nz;
    }
    if (mix_peak > 0) {
        ++s.mixed_nonzero_frames;
        ++a.seg_mixed_nz;
    }
    s.spu2_peak = std::max(s.spu2_peak, spu_peak);
    a.seg_spu2_peak = std::max(a.seg_spu2_peak, spu_peak);
    s.stream_peak = std::max(s.stream_peak, str_peak);
    a.seg_stream_peak = std::max(a.seg_stream_peak, str_peak);
    s.mixed_peak = std::max(s.mixed_peak, mix_peak);
    s.spu2_sum_sq += power_of(spu);
    s.stream_sum_sq += power_of(str);
    s.mixed_sum_sq += power_of(mix);
}

/** The gains the stream volume register sets for the left and right channels. */
StereoLevel stream_gain() {
    const uint32_t volume = sound_stream_volume();
    return {s15_gain(static_cast<uint16_t>(volume & kHalfWordMask)),
            s15_gain(static_cast<uint16_t>((volume >> kHalfWordBits) & kHalfWordMask))};
}

/** Passes the result of a MoTech audio call on, and throws when it is a refusal. */
int accepted(int status) {
    if (status < 0) {
        throw std::runtime_error(std::string("The audio mixer refused a call: ") +
                                 motech_status_name(status));
    }
    return status;
}

/** Plays the silent samples of a bus from their first frame, in place of its old voice. */
void start_bus(const MoTechAudioApi &api, Bus &bus, uint32_t audio_class) {
    if (bus.voice != 0) {
        accepted(api.stop_voice(api.self, bus.voice));
    }
    bus.samples.fill(0);
    bus.pcm = {bus.samples.data(), kBusFrames, kChannels, kSampleRateHz};
    const MoTechPlayDesc play{&bus.pcm, audio_class, 1.0f, 0.0f, true};
    bus.voice = accepted(api.play_pcm(api.self, &play));
}

/** Puts both buses back to silence at their first frame. */
void restart_buses(HostMix &host) {
    host.cursor = 0;
    start_bus(*host.api, host.spu, MOTECH_AUDIO_SFX);
    start_bus(*host.api, host.stream, MOTECH_AUDIO_MUSIC);
}

/** The host mix, created with every volume at one when no engine lent its cvars. */
HostMix &host_mix() {
    HostMix &host = audio().host;
    if (!host.mixer) {
        (void)audio_plugin(nullptr);
    }
    return host;
}

/** Renders frames of the sound chip and of the music into the buses at the cursor. */
void fill_buses(HostMix &host, size_t frames) {
    const uint8_t *spu_ram = sound_spu_ram();
    const MasterGain master = read_master_gain();
    StreamRuntime &st = audio().stream;
    const bool stream_play = sound_stream_playing() && st.file_size >= kStreamMinBytes;
    const StereoLevel str_gain = stream_gain();
    for (size_t f = host.cursor; f < host.cursor + frames; ++f) {
        store_frame(mix_spu(spu_ram, master), &host.spu.samples[f * kChannels]);
        store_frame(stream_play ? mix_stream(st, str_gain) : StereoLevel{},
                    &host.stream.samples[f * kChannels]);
    }
}

/** Mixes the frames at the cursor with MoTech, which reads the volumes, and moves the cursor. */
void mix_buses(HostMix &host, int16_t *out, size_t frames) {
    const MoTechAudioApi &api = *host.api;
    if (host.sfx_volume != nullptr) {
        accepted(api.set_gain(api.self, host.spu.voice, host.sfx_volume->value));
    }
    accepted(api.mix_frames(api.self, out, frames));
    for (size_t f = 0; f < frames; ++f) {
        const size_t at = (host.cursor + f) * kChannels;
        account_frame(&host.spu.samples[at], &host.stream.samples[at], out + f * kChannels);
    }
    host.cursor = (host.cursor + frames) % kBusFrames;
}

/** Appends a rendered block to the dump file, opening the file on first use. */
void dump_block(const int16_t *stereo, size_t frames) {
    AudioState &a = audio();
    maybe_open_wav();
    if (a.wav_file == nullptr) {
        return;
    }
    (void)std::fwrite(stereo, kBytesPerFrame, frames, a.wav_file);
    a.wav_data_bytes += static_cast<uint32_t>(frames * kBytesPerFrame);
}
} // namespace

uint8_t audio_decode_adpcm_block(const uint8_t *blk, int16_t out[28], int32_t &hist1,
                                 int32_t &hist2) {
    static constexpr std::array<int32_t, 5> kF0 = {0, 60, 115, 98, 122};
    static constexpr std::array<int32_t, 5> kF1 = {0, 0, -52, -55, -60};
    constexpr uint8_t max_shift = 12u;
    constexpr uint8_t default_shift = 9u;
    constexpr size_t header_bytes = 2u;
    constexpr unsigned data_bytes = 14u;
    constexpr int32_t nibble_range = 16;
    constexpr unsigned pred_shift = 6u;
    uint8_t shift = blk[0] & kNibbleMask;
    uint8_t filter = (blk[0] >> kNibbleBits) & kNibbleMask;
    if (shift > max_shift) {
        shift = default_shift;
    }
    if (filter >= kF0.size()) {
        filter = 0u;
    }
    const int32_t f0 = kF0[filter];
    const int32_t f1 = kF1[filter];
    const int32_t scale = 1 << (max_shift - shift);
    for (unsigned i = 0; i < data_bytes; ++i) {
        const uint8_t byte = blk[header_bytes + i];
        const std::array<uint8_t, 2> nibs = {
            static_cast<uint8_t>(byte & kNibbleMask),
            static_cast<uint8_t>((byte >> kNibbleBits) & kNibbleMask)};
        for (unsigned k = 0; k < 2u; ++k) {
            const int32_t raw = (nibs[k] & kNibbleSignBit) != 0u
                                    ? (static_cast<int32_t>(nibs[k]) - nibble_range)
                                    : static_cast<int32_t>(nibs[k]);
            const int32_t pred = (hist1 * f0 + hist2 * f1) >> pred_shift;
            const int32_t sample = std::clamp(raw * scale + pred, kSampleMin, kSampleMax);
            hist2 = hist1;
            hist1 = sample;
            out[i * 2u + k] = static_cast<int16_t>(sample);
        }
    }
    return blk[1];
}

const MoTechAudioApi &audio_plugin(MoTechCvarRegistry *cvars) {
    HostMix &host = audio().host;
    host = {};
    host.mixer.reset(motech_soft_mixer_create(kSampleRateHz, cvars));
    if (cvars != nullptr) {
        host.sfx_volume = motech_cvar_register(cvars, kSfxVolumeCvar, "1", MOTECH_CVAR_ARCHIVE);
    }
    if (!host.mixer || (cvars != nullptr && host.sfx_volume == nullptr)) {
        throw std::runtime_error("Cannot create the audio mixer");
    }
    host.api = motech_soft_mixer_api(host.mixer.get());
    restart_buses(host);
    return *host.api;
}

void audio_init(AudioDisc source) {
    disc = source;
    AudioState &a = audio();
    a.inited = true;
    a.stats_logging = dfs::sys::diagnostics().audio_stats;
    register_atexit();
}

void audio_reset() {
    close_wav();
    AudioState &a = audio();
    for (auto &core : a.voices) {
        for (auto &v : core) {
            v = VoiceRuntime{};
        }
    }
    a.stream = StreamRuntime{};
    restart_buses(host_mix());
    a.cadence = dfs::client::TickCadence::for_period_ns(kSampleRateHz, kVblankNs);
    a.vblank_count = 0;
    a.vblank_ns = kVblankNs;
    const std::lock_guard<std::mutex> lock(a.ring_mtx);
    const bool host_open = a.stats.host_open;
    a.stats = AudioStats{};
    a.stats.host_open = host_open;
    a.ring.clear();
}

bool audio_host_open() {
    if (dfs::sys::diagnostics().headless) {
        return false;
    }
    AudioState &a = audio();
    if (a.stats.host_open) {
        return true;
    }
    if (!a.inited) {
        audio_init();
    }
    a.stats.host_open = dfs::sys::audio_open(kSampleRateHz, pull_audio);
    return a.stats.host_open;
}

bool audio_host_is_open() {
    return audio().stats.host_open;
}

void audio_shutdown() {
    AudioState &a = audio();
    if (a.stats_logging && a.stats.frames > 0) {
        audio_log_stats("shutdown");
    }
    if (a.stats.host_open) {
        dfs::sys::audio_close();
    }
    a.stats.host_open = false;
    close_wav();
}

void audio_render_frames(int16_t *out_stereo, size_t frames) {
    if (!audio().inited) {
        audio_init();
    }
    sync_stream_source();
    sync_voices();
    HostMix &host = host_mix();
    BusSamples unheard{};
    for (size_t done = 0; done < frames;) {
        const size_t block = std::min(frames - done, kBusFrames - host.cursor);
        fill_buses(host, block);
        mix_buses(host, out_stereo != nullptr ? out_stereo + done * kChannels : unheard.data(),
                  block);
        done += block;
    }
}

void audio_set_vblank_ns(uint64_t ns) {
    if (ns == 0) {
        return;
    }
    audio().vblank_ns = ns;
    audio().cadence = dfs::client::TickCadence::for_period_ns(kSampleRateHz, ns);
}

uint64_t audio_vblank_ns() {
    return audio().vblank_ns;
}

void audio_vblank(bool heard) {
    AudioState &a = audio();
    if (!a.inited) {
        audio_init();
    }
    // The frames this tick owes come from the exact rational cadence, never from a device or wall
    // clock.
    const size_t frames = a.cadence.next();
    if (frames == 0) {
        return;
    }
    BusSamples buf{};
    size_t left = frames;
    while (left > 0) {
        const size_t chunk = std::min<size_t>(left, kBusFrames);
        audio_render_frames(buf.data(), chunk);
        if (heard) {
            push_host_frames(buf.data(), chunk);
            dump_block(buf.data(), chunk);
        }
        left -= chunk;
    }
    ++a.vblank_count;
    if (a.stats_logging && (a.vblank_count % kStatsTickInterval) == 0u) {
        audio_log_stats("tick");
    }
}

void audio_log_stats(const char *tag) {
    using ull = unsigned long long;
    const AudioState &a = audio();
    const AudioStats &s = a.stats;
    const double n = s.frames > 0 ? static_cast<double>(s.frames) : 1.0;
    const double spu_rms = std::sqrt(s.spu2_sum_sq / n);
    const double str_rms = std::sqrt(s.stream_sum_sq / n);
    const double mix_rms = std::sqrt(s.mixed_sum_sq / n);
    const char *trk =
        !a.stream.active_track.empty() ? a.stream.active_track.c_str() : sound_stream_track();
    (void)std::fprintf(
        stderr,
        "audio: tag=%s track=%s state=%u frames=%llu spu2_nz=%llu spu2_peak=%d spu2_rms=%.1f "
        "stream_nz=%llu stream_peak=%d stream_rms=%.1f mixed_nz=%llu mixed_peak=%d mixed_rms=%.1f "
        "seg_frames=%llu seg_spu2_nz=%llu seg_spu2_peak=%d seg_stream_nz=%llu seg_stream_peak=%d "
        "host_open=%d host_queued=%llu host_played=%llu\n",
        tag != nullptr ? tag : "stats", trk, sound_stream_state(), static_cast<ull>(s.frames),
        static_cast<ull>(s.spu2_nonzero_frames), s.spu2_peak, spu_rms,
        static_cast<ull>(s.stream_nonzero_frames), s.stream_peak, str_rms,
        static_cast<ull>(s.mixed_nonzero_frames), s.mixed_peak, mix_rms,
        static_cast<ull>(a.seg_frames), static_cast<ull>(a.seg_spu2_nz), a.seg_spu2_peak,
        static_cast<ull>(a.seg_stream_nz), a.seg_stream_peak, s.host_open ? 1 : 0,
        static_cast<ull>(s.host_frames_queued), static_cast<ull>(s.host_frames_played));
}

const AudioStats &audio_stats() {
    return audio().stats;
}

namespace {
using dfs::guest::fields;

/** Moves the samples of one decoded block. */
void walk_samples(dfs::guest::StateIo &io, std::array<int16_t, kAdpcmSamples> &samples) {
    for (int16_t &sample : samples) {
        io.value(sample);
    }
}
} // namespace

// The host ring, the MoTech buses, the dump file and the counters are not state.
void walk_mixer(dfs::guest::StateIo &io) {
    AudioState &a = audio();
    for (auto &core : a.voices) {
        for (VoiceRuntime &v : core) {
            fields(io, v.playing, v.releasing, v.end_after_block, v.seen_on_seq, v.seen_off_seq,
                   v.cur_addr, v.next_addr, v.lsa, v.hist1, v.hist2, v.prev_sample, v.sample_idx,
                   v.phase, v.env);
            walk_samples(io, v.decoded);
        }
    }
    StreamRuntime &s = a.stream;
    fields(io, s.seen_epoch, s.disc_lsn, s.file_size, s.pair_off, s.pair_half, s.block_in_half,
           s.pair_loaded, s.hist1_l, s.hist2_l, s.hist1_r, s.hist2_r, s.sample_idx, s.prev_l,
           s.prev_r, s.cur_l, s.cur_r, s.resamp_num, s.have_cur);
    dfs::guest::walk_bytes(io, s.active_track);
    io.block(s.pair_buf);
    walk_samples(io, s.dec_l);
    walk_samples(io, s.dec_r);
    uint64_t remainder = a.cadence.remainder(), period = a.vblank_ns;
    fields(io, period, remainder, a.vblank_count);
    if (io.loading()) {
        if (period != a.vblank_ns) {
            audio_set_vblank_ns(period);
        }
        a.cadence.resume_at(remainder);
    }
}
