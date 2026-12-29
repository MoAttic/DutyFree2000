// SPDX-License-Identifier: GPL-3.0-or-later
// The mix engine of the audio thread and the commands the guest thread sends it: tick snapshots,
// SPU RAM uploads and the positions after a jump of the tick clock.
#pragma once
#include "snd_music.h"
#include "snd_voice.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace dfs::client {
/** The SPU2 volume register unit of a gain of one. */
inline constexpr float kVolumeUnit = 16384.0f;
inline constexpr uint16_t kSweepFlag = 0x8000u;
inline constexpr uint16_t kLevelMask = 0x7fu;
inline constexpr float kLevelMax = 127.0f;
/** How far the music may stand from the tick clock after a jump before it seeks, one second. */
inline constexpr uint64_t kReseekFrames = kAudioRateHz;
/** The frames in which a note that a jump took away fades out. */
inline constexpr uint32_t kTailMsPerSecond = 1000;
inline constexpr size_t kTailFrames = size_t{kAudioRateHz} * kFadeMs / kTailMsPerSecond;
/** The place of each bus in the final sum. */
enum Bus : size_t { kBusSpu, kBusMusic, kBusEngine };

/** The volume cvars as gains. */
struct Volumes {
    float sfx = 1.0f;
    float music = 1.0f;
    float master = 1.0f;
};

/** The registers that decide what a tick sounds like, as they stood when it began. */
struct Snapshot {
    std::array<std::array<SoundVoiceState, kSoundVoices>, kSoundCores> voices{};
    std::array<StereoLevel, kSoundCores> master{};
    unsigned stream_state = 0;
    uint64_t stream_epoch = 0;
    uint32_t stream_lsn = 0;
    uint32_t stream_size = 0;
    StereoLevel stream_gain{};
    Volumes volumes{};
    std::string track;
};

/** One guest tick of sound. */
struct Tick {
    uint64_t stamp = 0;
    size_t frames = 0;
    Snapshot regs{};
    /** Where a render call wants its frames. */
    int16_t *capture = nullptr;
    /** True for a tick of the game, which goes into the dump. */
    bool dump = false;
    /** True when the tick waits for a song that still loads, so that each run renders the same. */
    bool wait = false;
};

/** Bytes the guest wrote to SPU RAM. Without bytes the span is cleared. */
struct Upload {
    uint32_t addr = 0;
    size_t size = 0;
    std::vector<uint8_t> bytes;
};

/** The positions on the tick clock and the whole SPU RAM, after they jumped. */
struct Rebase {
    SoundCursors voices{};
    uint64_t stream_frames = 0;
    uint64_t stream_epoch = 0;
    std::vector<uint8_t> ram;
};

using Command = std::variant<std::unique_ptr<Tick>, Upload, std::unique_ptr<Rebase>>;

/** The counters a track change restarts. */
struct Segment {
    uint64_t frames = 0;
    uint64_t spu2_nz = 0;
    uint64_t stream_nz = 0;
    uint64_t mixed_nz = 0;
    int32_t spu2_peak = 0;
    int32_t stream_peak = 0;
};

/** What a stats line says. */
struct Report {
    AudioStats stats{};
    Segment segment{};
    std::string track;
    unsigned stream_state = 0;
};

/** One voice as the audio thread plays it: the cursor and the decoder history. */
struct EngineVoice {
    VoiceCursor at{};
    int32_t hist1 = 0, hist2 = 0;
    int16_t prev_sample = 0;
    std::array<int16_t, kAdpcmSamples> decoded{};
};

/** Converts a 15 bit SPU2 volume register to a gain, honoring the sweep flag as a plain level. */
inline float s15_gain(uint16_t v) {
    if ((v & kSweepFlag) != 0u) {
        return static_cast<float>(v & kLevelMask) / kLevelMax;
    }
    const auto sv = static_cast<int16_t>(static_cast<int16_t>(v << 1) >> 1);
    return static_cast<float>(sv) / kVolumeUnit;
}

/** The louder of the two channels of a level, in whole samples. */
inline int32_t peak_of(const StereoLevel &level) {
    return static_cast<int32_t>(
        std::max(std::labs(std::lround(level.left)), std::labs(std::lround(level.right))));
}

/** Half the sum of the squares of the two channels, the power the RMS report averages. */
inline double power_of(const StereoLevel &level) {
    const double left = std::round(static_cast<double>(level.left));
    const double right = std::round(static_cast<double>(level.right));
    return 0.5 * (left * left + right * right);
}

/** The sound state of the audio thread. Only that thread touches it. */
class Engine {
  public:
    /** Reads tracks through the disc and counts into the report, which both outlive it. */
    Engine(const AudioDisc &disc, Report &report, dfs::client::MixMeter &meter, bool log)
        : disc_(disc), report_(report), meter_(meter), log_(log), ram_(kSpuRamBytes) {}

    /** Takes up the registers of a tick: key events and a changed track. */
    void apply(const Snapshot &regs, void (*log_switch)(const char *, const Report &)) {
        regs_ = regs;
        for (unsigned c = 0; c < kSoundCores; ++c) {
            for (unsigned v = 0; v < kSoundVoices; ++v) {
                EngineVoice &voice = voices_[c][v];
                if (dfs::client::sync_cursor_keys(voice.at, regs_.voices[c][v])) {
                    voice.hist1 = voice.hist2 = 0;
                    voice.prev_sample = 0;
                }
            }
        }
        report_.stream_state = regs_.stream_state;
        if (regs_.stream_epoch == epoch_) {
            return;
        }
        if (log_ && !report_.track.empty()) {
            log_switch("track-switch", report_);
        }
        report_.segment = Segment{};
        report_.track = regs_.track;
        epoch_ = regs_.stream_epoch;
        music_.open(disc_, regs_.stream_lsn, regs_.stream_size, 0);
    }

    /** Writes bytes into the SPU RAM of the thread, wrapping at its end. */
    void apply(const Upload &upload) {
        size_t addr = upload.addr % kSpuRamBytes;
        size_t done = 0;
        while (done < upload.size) {
            const size_t chunk = std::min(upload.size - done, kSpuRamBytes - addr);
            if (upload.bytes.empty()) {
                std::memset(ram_.data() + addr, 0, chunk);
            } else {
                std::memcpy(ram_.data() + addr, upload.bytes.data() + done, chunk);
            }
            done += chunk;
            addr = 0;
        }
    }

    /** Takes up the tick clock after it jumped. A note that still sounds goes on where it is, and
     *  one that is gone fades out from the memory it played. */
    void apply(Rebase &rebase) {
        fade_lost_notes(rebase.voices);
        ram_.swap(rebase.ram);
        for (unsigned c = 0; c < kSoundCores; ++c) {
            for (unsigned v = 0; v < kSoundVoices; ++v) {
                adopt(voices_[c][v], rebase.voices[c][v]);
            }
        }
        const uint64_t mine = music_.frames();
        const uint64_t off =
            mine > rebase.stream_frames ? mine - rebase.stream_frames : rebase.stream_frames - mine;
        seek_ = rebase.stream_epoch != epoch_ || off > kReseekFrames;
        seek_frames_ = rebase.stream_frames;
        epoch_ = rebase.stream_epoch;
    }

    /** Renders frames into out. The engine bus holds the frames of the engine's own sounds. */
    void render(int16_t *out, size_t frames, const int16_t *engine_bus, bool wait) {
        if (seek_) {
            seek_ = false;
            report_.track = regs_.track;
            music_.open(disc_, regs_.stream_lsn, regs_.stream_size, seek_frames_);
        }
        spu_.assign(frames, StereoLevel{});
        mix_spu(spu_);
        for (size_t f = 0; f < frames; ++f) {
            std::array<StereoLevel, dfs::client::kBusCount> buses{};
            StereoLevel spu = spu_[f];
            if (tail_at_ < kTailFrames) {
                spu.left += tail_[tail_at_].left;
                spu.right += tail_[tail_at_].right;
                ++tail_at_;
            }
            const StereoLevel str = music_.frame(regs_.stream_state, regs_.stream_gain, wait);
            const float sfx = regs_.volumes.sfx * regs_.volumes.master;
            const float song = regs_.volumes.music * regs_.volumes.master;
            buses[kBusSpu] = {spu.left * sfx, spu.right * sfx};
            buses[kBusMusic] = {str.left * song, str.right * song};
            buses[kBusEngine] = {static_cast<float>(engine_bus[f * kChannels]),
                                 static_cast<float>(engine_bus[f * kChannels + 1])};
            int16_t *frame = out + f * kChannels;
            limiter_.frame(buses, frame, meter_);
            account(spu, str, {static_cast<float>(frame[0]), static_cast<float>(frame[1])});
        }
    }

  private:
    /** Enters the block of a voice and decodes it. */
    void decode_block(EngineVoice &voice) {
        dfs::client::enter_block(voice.at, ram_.data());
        const uint32_t addr = voice.at.cur_addr & dfs::client::kSpuAddrMask;
        audio_decode_adpcm_block(ram_.data() + addr, voice.decoded.data(), voice.hist1,
                                 voice.hist2);
    }

    /** True when a voice plays the note that the tick clock has. Two notes may share a count after
     *  a rollback, and a note may have seen a key off that never came. */
    static bool same_note(const VoiceCursor &mine, const VoiceCursor &clock) {
        return mine.seen_on_seq == clock.seen_on_seq && mine.start == clock.start &&
               mine.seen_off_seq <= clock.seen_off_seq;
    }

    /** Renders the end of every note that the tick clock lost, under a ramp to silence, on top of
     *  what is left of the last such end. */
    void fade_lost_notes(const SoundCursors &clock) {
        std::array<StereoLevel, kTailFrames> tail{};
        std::copy(tail_.begin() + static_cast<std::ptrdiff_t>(tail_at_), tail_.end(), tail.begin());
        for (unsigned c = 0; c < kSoundCores; ++c) {
            for (unsigned v = 0; v < kSoundVoices; ++v) {
                if (!same_note(voices_[c][v].at, clock[c][v])) {
                    fade_voice(voices_[c][v], regs_.voices[c][v], regs_.master[c], tail);
                }
            }
        }
        tail_ = tail;
        tail_at_ = 0;
    }

    /** Adds the next frames of one voice to a tail under a ramp to silence. */
    void fade_voice(EngineVoice &voice, const SoundVoiceState &vs, const StereoLevel &master,
                    std::array<StereoLevel, kTailFrames> &tail) {
        std::array<StereoLevel, kTailFrames> one{};
        mix_voice(voice, vs, master, one);
        for (size_t f = 0; f < kTailFrames; ++f) {
            const float ramp =
                static_cast<float>(kTailFrames - 1 - f) / static_cast<float>(kTailFrames);
            tail[f].left += one[f].left * ramp;
            tail[f].right += one[f].right * ramp;
        }
    }

    /** Moves a voice to where the tick clock has it, when that is another note. */
    void adopt(EngineVoice &voice, const VoiceCursor &at) {
        if (same_note(voice.at, at)) {
            return;
        }
        voice = EngineVoice{};
        voice.at = at;
        if (at.playing && at.sample_idx < kAdpcmSamples) {
            const uint32_t addr = at.cur_addr & dfs::client::kSpuAddrMask;
            audio_decode_adpcm_block(ram_.data() + addr, voice.decoded.data(), voice.hist1,
                                     voice.hist2);
        }
    }

    /** The next mono sample of one voice under its envelope, 0 while it makes no sound. */
    float voice_sample(EngineVoice &voice, const SoundVoiceState &vs) {
        VoiceCursor &at = voice.at;
        if (!at.playing || !dfs::client::step_envelope(at, vs) || vs.pitch == 0u) {
            return 0.0f;
        }
        if (at.sample_idx >= kAdpcmSamples) {
            decode_block(voice);
        }
        const auto next = static_cast<float>(voice.decoded[at.sample_idx]);
        const auto prev = static_cast<float>(voice.prev_sample);
        const float s = prev + (next - prev) * (static_cast<float>(at.phase) /
                                                static_cast<float>(dfs::client::kPhaseOne));
        const float env = static_cast<float>(at.level) / dfs::client::kEnvelopeUnit;
        dfs::client::advance_cursor(
            at, vs.pitch, [&](uint8_t index) { voice.prev_sample = voice.decoded[index]; },
            [&] { decode_block(voice); });
        return s * env;
    }

    /** Adds the next frames of one voice to a bus at its core's master gain. */
    void mix_voice(EngineVoice &voice, const SoundVoiceState &vs, const StereoLevel &master,
                   std::span<StereoLevel> bus) {
        if (!voice.at.playing) {
            return;
        }
        mono_.resize(bus.size());
        for (float &sample : mono_) {
            sample = voice_sample(voice, vs);
        }
        split_.add(mono_, {s15_gain(vs.voll) * master.left, s15_gain(vs.volr) * master.right}, bus);
    }

    /** Adds every SPU2 voice to a silent bus. */
    void mix_spu(std::span<StereoLevel> bus) {
        for (unsigned c = 0; c < kSoundCores; ++c) {
            for (unsigned v = 0; v < kSoundVoices; ++v) {
                mix_voice(voices_[c][v], regs_.voices[c][v], regs_.master[c], bus);
            }
        }
    }

    /** Counts one rendered frame into the totals and the segment counters. */
    void account(const StereoLevel &spu, const StereoLevel &str, const StereoLevel &mix) {
        AudioStats &s = report_.stats;
        Segment &seg = report_.segment;
        const int32_t spu_peak = peak_of(spu);
        const int32_t str_peak = peak_of(str);
        const int32_t mix_peak = peak_of(mix);
        ++s.frames;
        ++seg.frames;
        s.spu2_nonzero_frames += spu_peak > 0 ? 1u : 0u;
        seg.spu2_nz += spu_peak > 0 ? 1u : 0u;
        s.stream_nonzero_frames += str_peak > 0 ? 1u : 0u;
        seg.stream_nz += str_peak > 0 ? 1u : 0u;
        s.mixed_nonzero_frames += mix_peak > 0 ? 1u : 0u;
        seg.mixed_nz += mix_peak > 0 ? 1u : 0u;
        s.spu2_peak = std::max(s.spu2_peak, spu_peak);
        seg.spu2_peak = std::max(seg.spu2_peak, spu_peak);
        s.stream_peak = std::max(s.stream_peak, str_peak);
        seg.stream_peak = std::max(seg.stream_peak, str_peak);
        s.mixed_peak = std::max(s.mixed_peak, mix_peak);
        s.spu2_sum_sq += power_of(spu);
        s.stream_sum_sq += power_of(str);
        s.mixed_sum_sq += power_of(mix);
    }

    const AudioDisc &disc_;
    Report &report_;
    dfs::client::MixMeter &meter_;
    bool log_;
    std::vector<uint8_t> ram_;
    Snapshot regs_{};
    std::array<std::array<EngineVoice, kSoundVoices>, kSoundCores> voices_{};
    /** The split of a voice, its mono samples and the bus of all voices. */
    dfs::client::VoiceSplit split_;
    std::vector<float> mono_;
    std::vector<StereoLevel> spu_;
    /** The faded ends of the notes a jump took away, and how much of them has played. */
    std::array<StereoLevel, kTailFrames> tail_{};
    size_t tail_at_ = kTailFrames;
    Music music_;
    Limiter limiter_;
    uint64_t epoch_ = 0;
    bool seek_ = false;
    uint64_t seek_frames_ = 0;
};
} // namespace dfs::client
