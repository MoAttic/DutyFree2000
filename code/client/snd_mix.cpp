// SPDX-License-Identifier: GPL-3.0-or-later
// PS2 SPU2 ADPCM voice mixer, STREAM .MSC decoder, WAV dump, and host audio ring.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include "sys/sys_public.h"
#include "snd_public.h"

namespace {
AudioDisc disc{};
float host_master = 1.0f, host_music = 1.0f, host_sfx = 1.0f;
constexpr uint32_t kSampleRate = 48000;
constexpr uint64_t kVblankNs = 16683333ull;
constexpr uint32_t kStreamChunkPair = 0x10000u;
constexpr uint32_t kStreamSectorsPerPair = kStreamChunkPair / 2048u; // 32 sectors
constexpr size_t kRingCapacityFrames = 32768;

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
    std::array<int16_t, 28> decoded{};
    uint8_t sample_idx = 28;
    uint32_t phase = 0;
    float env = 0.0f;
};

struct StreamRuntime {
    uint64_t seen_epoch = 0;
    std::string active_track;
    uint32_t disc_lsn = 0;
    uint32_t file_size = 0;
    uint32_t pair_off = 0;
    uint32_t pair_half = 0;
    uint32_t block_in_half = 0;
    std::array<uint8_t, kStreamChunkPair> pair_buf{};
    bool pair_loaded = false;
    int32_t hist1_l = 0, hist2_l = 0;
    int32_t hist1_r = 0, hist2_r = 0;
    std::array<int16_t, 28> dec_l{}, dec_r{};
    uint8_t sample_idx = 28;
    int16_t prev_l = 0, prev_r = 0;
    int16_t cur_l = 0, cur_r = 0;
    uint32_t resamp_num = 0; // 147/160 = 44100/48000
    bool have_cur = false;
};

struct AudioState {
    std::array<std::array<VoiceRuntime, 24>, 2> voices{};
    StreamRuntime stream{};
    AudioStats stats{};
    uint64_t seg_frames = 0;
    uint64_t seg_spu2_nz = 0;
    uint64_t seg_stream_nz = 0;
    uint64_t seg_mixed_nz = 0;
    int32_t seg_spu2_peak = 0;
    int32_t seg_stream_peak = 0;
    uint64_t vblank_acc = 0;
    uint64_t vblank_count = 0;
    uint64_t vblank_ns = kVblankNs;
    bool inited = false;
    bool atexit_registered = false;
    bool stats_env = false;
    FILE *wav_file = nullptr;
    uint32_t wav_data_bytes = 0;
    std::mutex ring_mtx;
    std::array<int16_t, kRingCapacityFrames * 2> ring{};
    size_t ring_read = 0;
    size_t ring_write = 0;
    size_t ring_count = 0;
} g_audio;

float s15_gain(uint16_t v) {
    if (v & 0x8000u) return static_cast<float>(v & 0x7fu) / 127.0f;
    int16_t sv = static_cast<int16_t>(static_cast<int16_t>(v << 1) >> 1);
    return static_cast<float>(sv) / 16384.0f;
}

void write_wav_header(FILE *f, uint32_t data_bytes) {
    uint32_t riff_size = 36u + data_bytes;
    uint32_t byte_rate = kSampleRate * 4u;
    uint16_t block_align = 4u;
    uint16_t bits = 16u;
    uint16_t channels = 2u;
    uint16_t pcm = 1u;
    uint32_t fmt_size = 16u;
    uint32_t sr = kSampleRate;
    std::fseek(f, 0, SEEK_SET);
    std::fwrite("RIFF", 1, 4, f);
    std::fwrite(&riff_size, 4, 1, f);
    std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmt_size, 4, 1, f);
    std::fwrite(&pcm, 2, 1, f);
    std::fwrite(&channels, 2, 1, f);
    std::fwrite(&sr, 4, 1, f);
    std::fwrite(&byte_rate, 4, 1, f);
    std::fwrite(&block_align, 2, 1, f);
    std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f);
    std::fwrite(&data_bytes, 4, 1, f);
}

void close_wav() {
    if (!g_audio.wav_file) return;
    write_wav_header(g_audio.wav_file, g_audio.wav_data_bytes);
    std::fclose(g_audio.wav_file);
    g_audio.wav_file = nullptr;
    g_audio.wav_data_bytes = 0;
}

void maybe_open_wav() {
    if (g_audio.wav_file) return;
    const char *path = std::getenv("TS_AUDIO_DUMP");
    if (!path || !path[0]) return;
    g_audio.wav_file = std::fopen(path, "wb");
    if (g_audio.wav_file) {
        g_audio.wav_data_bytes = 0;
        write_wav_header(g_audio.wav_file, 0);
    }
}

void register_atexit() {
    if (!g_audio.atexit_registered) {
        std::atexit(audio_shutdown);
        g_audio.atexit_registered = true;
    }
}

void pull_audio(int16_t *dst, size_t want_frames) {
    std::lock_guard<std::mutex> lk(g_audio.ring_mtx);
    size_t take = std::min(want_frames, g_audio.ring_count);
    for (size_t i = 0; i < take; ++i) {
        size_t idx = (g_audio.ring_read + i) % kRingCapacityFrames;
        dst[i * 2] = g_audio.ring[idx * 2];
        dst[i * 2 + 1] = g_audio.ring[idx * 2 + 1];
    }
    if (take < want_frames) {
        std::memset(dst + take * 2, 0, (want_frames - take) * 4u);
    }
    g_audio.ring_read = (g_audio.ring_read + take) % kRingCapacityFrames;
    g_audio.ring_count -= take;
    g_audio.stats.host_frames_played += take;
}

void push_host_frames(const int16_t *stereo, size_t frames) {
    if (!g_audio.stats.host_open || !frames) return;
    std::lock_guard<std::mutex> lk(g_audio.ring_mtx);
    if (frames >= kRingCapacityFrames) {
        stereo += (frames - kRingCapacityFrames) * 2;
        frames = kRingCapacityFrames;
        g_audio.ring_read = 0;
        g_audio.ring_write = 0;
        g_audio.ring_count = 0;
    } else if (g_audio.ring_count + frames > kRingCapacityFrames) {
        size_t drop = g_audio.ring_count + frames - kRingCapacityFrames;
        g_audio.ring_read = (g_audio.ring_read + drop) % kRingCapacityFrames;
        g_audio.ring_count -= drop;
    }
    for (size_t i = 0; i < frames; ++i) {
        g_audio.ring[g_audio.ring_write * 2] = stereo[i * 2];
        g_audio.ring[g_audio.ring_write * 2 + 1] = stereo[i * 2 + 1];
        g_audio.ring_write = (g_audio.ring_write + 1) % kRingCapacityFrames;
    }
    g_audio.ring_count += frames;
    g_audio.stats.host_frames_queued += frames;
}

void decode_voice_block(VoiceRuntime &rt, const uint8_t *spu_ram) {
    uint32_t addr = rt.cur_addr & 0x1ffff0u;
    uint8_t flags = audio_decode_adpcm_block(spu_ram + addr, rt.decoded.data(), rt.hist1, rt.hist2);
    if (flags & 4u) rt.lsa = addr;
    if (flags & 1u) {
        if (flags & 2u) {
            rt.next_addr = rt.lsa & 0x1ffff0u;
            rt.end_after_block = false;
        } else {
            rt.next_addr = (addr + 16u) & 0x1ffff0u;
            rt.end_after_block = true;
        }
    } else {
        rt.next_addr = (addr + 16u) & 0x1ffff0u;
        rt.end_after_block = false;
    }
    rt.sample_idx = 0;
}

bool load_stream_pair(StreamRuntime &st) {
    if (st.file_size < 32u) return false;
    if (st.pair_off >= st.file_size) {
        st.pair_off = 0;
        st.hist1_l = st.hist2_l = st.hist1_r = st.hist2_r = 0;
    }
    uint32_t avail = std::min<uint32_t>(kStreamChunkPair, st.file_size - st.pair_off);
    st.pair_half = (avail / 2u) & ~15u;
    if (st.pair_half < 16u) {
        st.pair_off = 0;
        st.hist1_l = st.hist2_l = st.hist1_r = st.hist2_r = 0;
        avail = std::min<uint32_t>(kStreamChunkPair, st.file_size);
        st.pair_half = (avail / 2u) & ~15u;
        if (st.pair_half < 16u) return false;
    }
    uint32_t sector_off = st.pair_off / 2048u;
    uint32_t need_sectors = (st.pair_half * 2u + 2047u) / 2048u;
    const auto count = std::min(need_sectors, kStreamSectorsPerPair);
    if (!disc.read || disc.read(st.disc_lsn + sector_off, count, st.pair_buf.data()) != count) return false;
    st.block_in_half = 0;
    st.pair_loaded = true;
    return true;
}

bool stream_next_44k_frame(StreamRuntime &st, int16_t &out_l, int16_t &out_r) {
    if (st.sample_idx >= 28u) {
        if (!st.pair_loaded || st.block_in_half * 16u >= st.pair_half) {
            if (st.pair_loaded) st.pair_off += st.pair_half * 2u;
            if (!load_stream_pair(st)) return false;
        }
        uint32_t off_l = st.block_in_half * 16u;
        uint32_t off_r = st.pair_half + st.block_in_half * 16u;
        audio_decode_adpcm_block(st.pair_buf.data() + off_l, st.dec_l.data(), st.hist1_l, st.hist2_l);
        audio_decode_adpcm_block(st.pair_buf.data() + off_r, st.dec_r.data(), st.hist1_r, st.hist2_r);
        ++st.block_in_half;
        st.sample_idx = 0;
    }
    out_l = st.dec_l[st.sample_idx];
    out_r = st.dec_r[st.sample_idx];
    ++st.sample_idx;
    return true;
}

void sync_stream_source() {
    StreamRuntime &st = g_audio.stream;
    uint64_t epoch = sound_stream_epoch();
    if (epoch == st.seen_epoch) return;
    if (g_audio.stats_env && !st.active_track.empty()) {
        audio_log_stats("track-switch");
    }
    g_audio.seg_frames = 0;
    g_audio.seg_spu2_nz = 0;
    g_audio.seg_stream_nz = 0;
    g_audio.seg_mixed_nz = 0;
    g_audio.seg_spu2_peak = 0;
    g_audio.seg_stream_peak = 0;
    st.seen_epoch = epoch;
    st.active_track = sound_stream_track();
    st.disc_lsn = 0;
    st.file_size = 0;
    st.pair_off = 0;
    st.pair_half = 0;
    st.block_in_half = 0;
    st.pair_loaded = false;
    st.hist1_l = st.hist2_l = st.hist1_r = st.hist2_r = 0;
    st.sample_idx = 28;
    st.prev_l = st.prev_r = st.cur_l = st.cur_r = 0;
    st.resamp_num = 0;
    st.have_cur = false;
    if (!st.active_track.empty()) {
        uint32_t size = 0, lsn = 0;
        if (disc.find && disc.find(st.active_track.c_str(), &size, &lsn)) {
            st.disc_lsn = lsn;
            st.file_size = size;
        }
    }
}
} // namespace

uint8_t audio_decode_adpcm_block(const uint8_t *blk, int16_t out[28], int32_t &hist1, int32_t &hist2) {
    static constexpr int32_t kF0[5] = {0, 60, 115, 98, 122};
    static constexpr int32_t kF1[5] = {0, 0, -52, -55, -60};
    uint8_t shift = blk[0] & 0x0fu;
    uint8_t filter = (blk[0] >> 4) & 0x0fu;
    if (shift > 12u) shift = 9u;
    if (filter > 4u) filter = 0u;
    int32_t f0 = kF0[filter], f1 = kF1[filter];
    int32_t scale = 1 << (12u - shift);
    for (unsigned i = 0; i < 14u; ++i) {
        uint8_t byte = blk[2u + i];
        uint8_t nibs[2] = {static_cast<uint8_t>(byte & 0x0fu), static_cast<uint8_t>((byte >> 4) & 0x0fu)};
        for (unsigned k = 0; k < 2u; ++k) {
            int32_t s = (nibs[k] & 8u) ? (static_cast<int32_t>(nibs[k]) - 16) : static_cast<int32_t>(nibs[k]);
            int32_t pred = (hist1 * f0 + hist2 * f1) >> 6;
            int32_t sample = s * scale + pred;
            sample = std::clamp(sample, -32768, 32767);
            hist2 = hist1;
            hist1 = sample;
            out[i * 2u + k] = static_cast<int16_t>(sample);
        }
    }
    return blk[1];
}

void audio_init(AudioDisc source) {
    disc = source;
    g_audio.inited = true;
    g_audio.stats_env = std::getenv("TS_AUDIO_STATS") != nullptr;
    register_atexit();
}

void audio_reset() {
    close_wav();
    for (auto &core : g_audio.voices) for (auto &v : core) v = VoiceRuntime{};
    g_audio.stream = StreamRuntime{};
    g_audio.vblank_acc = 0;
    g_audio.vblank_count = 0;
    g_audio.vblank_ns = kVblankNs;
    std::lock_guard<std::mutex> lk(g_audio.ring_mtx);
    bool host_open = g_audio.stats.host_open;
    g_audio.stats = AudioStats{};
    g_audio.stats.host_open = host_open;
    g_audio.ring_read = 0;
    g_audio.ring_write = 0;
    g_audio.ring_count = 0;
}

bool audio_host_open() {
    if (!std::getenv("TS_WINDOW")) return false;
    if (g_audio.stats.host_open) return true;
    if (!g_audio.inited) audio_init();
    g_audio.stats.host_open = dfs::sys::audio_open(kSampleRate, pull_audio);
    return g_audio.stats.host_open;
}

bool audio_host_is_open() { return g_audio.stats.host_open; }

void audio_shutdown() {
    if (g_audio.stats_env && g_audio.stats.frames > 0) {
        audio_log_stats("shutdown");
    }
    if (g_audio.stats.host_open) dfs::sys::audio_close();
    g_audio.stats.host_open = false;
    close_wav();
}

void audio_host_volume(int master, int music, int sfx) {
    host_master = std::clamp(master, 0, 100) / 100.0f;
    host_music = std::clamp(music, 0, 100) / 100.0f;
    host_sfx = std::clamp(sfx, 0, 100) / 100.0f;
}

void audio_render_frames(int16_t *out_stereo, size_t frames) {
    if (!g_audio.inited) audio_init();
    sync_stream_source();
    const uint8_t *spu_ram = sound_spu_ram();
    int16_t mvol_l_raw[2]{}, mvol_r_raw[2]{};
    sound_core_master_volume(0, mvol_l_raw[0], mvol_r_raw[0]);
    sound_core_master_volume(1, mvol_l_raw[1], mvol_r_raw[1]);
    float mvol_l[2] = {static_cast<float>(mvol_l_raw[0]) / 16384.0f, static_cast<float>(mvol_l_raw[1]) / 16384.0f};
    float mvol_r[2] = {static_cast<float>(mvol_r_raw[0]) / 16384.0f, static_cast<float>(mvol_r_raw[1]) / 16384.0f};

    for (unsigned c = 0; c < 2u; ++c) {
        for (unsigned v = 0; v < 24u; ++v) {
            const SoundVoiceState &vs = sound_voice(c, v);
            VoiceRuntime &rt = g_audio.voices[c][v];
            if (vs.key_on_seq != rt.seen_on_seq) {
                rt.seen_on_seq = vs.key_on_seq;
                rt.seen_off_seq = vs.key_off_seq;
                rt.cur_addr = vs.ssa & 0x1ffff0u;
                rt.lsa = vs.lsa_set ? (vs.lsa & 0x1ffff0u) : rt.cur_addr;
                rt.hist1 = 0;
                rt.hist2 = 0;
                rt.prev_sample = 0;
                rt.sample_idx = 28;
                rt.phase = 0;
                rt.end_after_block = false;
                rt.playing = true;
                rt.releasing = false;
                uint8_t ar = (vs.adsr1 >> 8) & 0x7fu;
                rt.env = (ar == 0u) ? 1.0f : 0.0f;
            } else if (vs.key_off_seq != rt.seen_off_seq) {
                rt.seen_off_seq = vs.key_off_seq;
                if (rt.playing) rt.releasing = true;
            }
        }
    }

    StreamRuntime &st = g_audio.stream;
    bool stream_play = sound_stream_playing() && st.file_size >= 32u;
    uint32_t st_vol = sound_stream_volume();
    float st_gain_l = s15_gain(static_cast<uint16_t>(st_vol & 0xffffu));
    float st_gain_r = s15_gain(static_cast<uint16_t>((st_vol >> 16) & 0xffffu));

    for (size_t f = 0; f < frames; ++f) {
        float spu_l = 0.0f, spu_r = 0.0f;
        for (unsigned c = 0; c < 2u; ++c) {
            for (unsigned v = 0; v < 24u; ++v) {
                VoiceRuntime &rt = g_audio.voices[c][v];
                if (!rt.playing) continue;
                const SoundVoiceState &vs = sound_voice(c, v);
                if (rt.releasing) {
                    uint8_t rr = vs.adsr2 & 0x1fu;
                    float rel_samples = 64.0f + static_cast<float>(rr) * 256.0f;
                    rt.env -= 1.0f / rel_samples;
                    if (rt.env <= 0.0f) {
                        rt.env = 0.0f;
                        rt.playing = false;
                        rt.releasing = false;
                        continue;
                    }
                } else if (rt.env < 1.0f) {
                    uint8_t ar = (vs.adsr1 >> 8) & 0x7fu;
                    float atk_samples = std::max(1.0f, static_cast<float>(ar) * 4.0f);
                    rt.env = std::min(1.0f, rt.env + 1.0f / atk_samples);
                }
                if (vs.pitch == 0u) continue;
                if (rt.sample_idx >= 28u) decode_voice_block(rt, spu_ram);
                int16_t s1 = rt.decoded[rt.sample_idx];
                float frac = static_cast<float>(rt.phase) / 4096.0f;
                float s = static_cast<float>(rt.prev_sample) + (static_cast<float>(s1) - static_cast<float>(rt.prev_sample)) * frac;
                float gl = s15_gain(vs.voll) * mvol_l[c] * rt.env;
                float gr = s15_gain(vs.volr) * mvol_r[c] * rt.env;
                spu_l += s * gl;
                spu_r += s * gr;

                rt.phase += vs.pitch;
                while (rt.phase >= 4096u) {
                    rt.phase -= 4096u;
                    rt.prev_sample = rt.decoded[rt.sample_idx];
                    ++rt.sample_idx;
                    if (rt.sample_idx >= 28u) {
                        if (rt.end_after_block) {
                            rt.playing = false;
                            rt.releasing = false;
                            sound_voice_ended(c, v);
                            break;
                        }
                        rt.cur_addr = rt.next_addr;
                        if (rt.phase >= 4096u) decode_voice_block(rt, spu_ram);
                    }
                }
            }
        }

        float str_l = 0.0f, str_r = 0.0f;
        if (stream_play) {
            if (!st.have_cur) {
                if (stream_next_44k_frame(st, st.cur_l, st.cur_r)) {
                    st.prev_l = st.cur_l;
                    st.prev_r = st.cur_r;
                    st.have_cur = true;
                }
            }
            if (st.have_cur) {
                float frac = static_cast<float>(st.resamp_num) / 160.0f;
                float il = static_cast<float>(st.prev_l) + (static_cast<float>(st.cur_l) - static_cast<float>(st.prev_l)) * frac;
                float ir = static_cast<float>(st.prev_r) + (static_cast<float>(st.cur_r) - static_cast<float>(st.prev_r)) * frac;
                str_l = il * st_gain_l;
                str_r = ir * st_gain_r;

                st.resamp_num += 147u;
                while (st.resamp_num >= 160u) {
                    st.resamp_num -= 160u;
                    st.prev_l = st.cur_l;
                    st.prev_r = st.cur_r;
                    if (!stream_next_44k_frame(st, st.cur_l, st.cur_r)) {
                        st.cur_l = 0;
                        st.cur_r = 0;
                        break;
                    }
                }
            }
        }

        int32_t mix_l = std::clamp<int32_t>(static_cast<int32_t>(std::lround(host_master * (host_sfx * spu_l + host_music * str_l))), -32768, 32767);
        int32_t mix_r = std::clamp<int32_t>(static_cast<int32_t>(std::lround(host_master * (host_sfx * spu_r + host_music * str_r))), -32768, 32767);
        if (out_stereo) {
            out_stereo[f * 2] = static_cast<int16_t>(mix_l);
            out_stereo[f * 2 + 1] = static_cast<int16_t>(mix_r);
        }

        int32_t spu_i = std::max(std::abs(static_cast<int32_t>(std::lround(spu_l))), std::abs(static_cast<int32_t>(std::lround(spu_r))));
        int32_t str_i = std::max(std::abs(static_cast<int32_t>(std::lround(str_l))), std::abs(static_cast<int32_t>(std::lround(str_r))));
        int32_t mix_i = std::max(std::abs(mix_l), std::abs(mix_r));
        ++g_audio.stats.frames;
        ++g_audio.seg_frames;
        if (spu_i > 0) { ++g_audio.stats.spu2_nonzero_frames; ++g_audio.seg_spu2_nz; }
        if (str_i > 0) { ++g_audio.stats.stream_nonzero_frames; ++g_audio.seg_stream_nz; }
        if (mix_i > 0) { ++g_audio.stats.mixed_nonzero_frames; ++g_audio.seg_mixed_nz; }
        if (spu_i > g_audio.stats.spu2_peak) g_audio.stats.spu2_peak = spu_i;
        if (spu_i > g_audio.seg_spu2_peak) g_audio.seg_spu2_peak = spu_i;
        if (str_i > g_audio.stats.stream_peak) g_audio.stats.stream_peak = str_i;
        if (str_i > g_audio.seg_stream_peak) g_audio.seg_stream_peak = str_i;
        if (mix_i > g_audio.stats.mixed_peak) g_audio.stats.mixed_peak = mix_i;
        g_audio.stats.spu2_sum_sq += 0.5 * (static_cast<double>(spu_l) * spu_l + static_cast<double>(spu_r) * spu_r);
        g_audio.stats.stream_sum_sq += 0.5 * (static_cast<double>(str_l) * str_l + static_cast<double>(str_r) * str_r);
        g_audio.stats.mixed_sum_sq += 0.5 * (static_cast<double>(mix_l) * mix_l + static_cast<double>(mix_r) * mix_r);
    }
}

void audio_set_vblank_ns(uint64_t ns) {
    if (ns) g_audio.vblank_ns = ns;
}

uint64_t audio_vblank_ns() { return g_audio.vblank_ns; }

void audio_vblank() {
    if (!g_audio.inited) audio_init();
    g_audio.vblank_acc += static_cast<uint64_t>(kSampleRate) * g_audio.vblank_ns;
    size_t frames = static_cast<size_t>(g_audio.vblank_acc / 1000000000ull);
    g_audio.vblank_acc %= 1000000000ull;
    if (!frames) return;
    std::array<int16_t, 1024 * 2> buf{};
    size_t left = frames;
    while (left > 0) {
        size_t chunk = std::min<size_t>(left, 1024u);
        audio_render_frames(buf.data(), chunk);
        if (g_audio.stats.host_open) push_host_frames(buf.data(), chunk);
        maybe_open_wav();
        if (g_audio.wav_file) {
            std::fwrite(buf.data(), 4, chunk, g_audio.wav_file);
            g_audio.wav_data_bytes += static_cast<uint32_t>(chunk * 4u);
        }
        left -= chunk;
    }
    ++g_audio.vblank_count;
    if (g_audio.stats_env && (g_audio.vblank_count % 300u) == 0u) {
        audio_log_stats("tick");
    }
}

void audio_log_stats(const char *tag) {
    const AudioStats &s = g_audio.stats;
    double n = s.frames > 0 ? static_cast<double>(s.frames) : 1.0;
    double spu_rms = std::sqrt(s.spu2_sum_sq / n);
    double str_rms = std::sqrt(s.stream_sum_sq / n);
    double mix_rms = std::sqrt(s.mixed_sum_sq / n);
    const char *trk = !g_audio.stream.active_track.empty() ? g_audio.stream.active_track.c_str() : sound_stream_track();
    std::fprintf(stderr,
                 "audio: tag=%s track=%s state=%u frames=%llu spu2_nz=%llu spu2_peak=%d spu2_rms=%.1f "
                 "stream_nz=%llu stream_peak=%d stream_rms=%.1f mixed_nz=%llu mixed_peak=%d mixed_rms=%.1f "
                 "seg_frames=%llu seg_spu2_nz=%llu seg_spu2_peak=%d seg_stream_nz=%llu seg_stream_peak=%d "
                 "host_open=%d host_queued=%llu host_played=%llu\n",
                 tag ? tag : "stats", trk, sound_stream_state(),
                 (unsigned long long)s.frames,
                 (unsigned long long)s.spu2_nonzero_frames, s.spu2_peak, spu_rms,
                 (unsigned long long)s.stream_nonzero_frames, s.stream_peak, str_rms,
                 (unsigned long long)s.mixed_nonzero_frames, s.mixed_peak, mix_rms,
                 (unsigned long long)g_audio.seg_frames,
                 (unsigned long long)g_audio.seg_spu2_nz, g_audio.seg_spu2_peak,
                 (unsigned long long)g_audio.seg_stream_nz, g_audio.seg_stream_peak,
                 s.host_open ? 1 : 0,
                 (unsigned long long)s.host_frames_queued,
                 (unsigned long long)s.host_frames_played);
}

const AudioStats &audio_stats() { return g_audio.stats; }
