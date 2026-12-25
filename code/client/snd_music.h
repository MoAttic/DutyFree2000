// SPDX-License-Identifier: GPL-3.0-or-later
// The STREAM .MSC music as the audio thread plays it: the track decoded two seconds ahead on its
// own thread and resampled from 44.1 kHz to the mix rate.
#pragma once
#include "snd_public.h"
#include "snd_ring.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <vector>

namespace dfs::client {
/** The mix is stereo. */
inline constexpr size_t kChannels = 2;
inline constexpr uint32_t kStreamRateHz = 44100;
inline constexpr uint32_t kRateDivisor = std::gcd(kStreamRateHz, kAudioRateHz);
/** Source frames per output frame as a fraction in lowest terms. */
inline constexpr uint32_t kResampleNum = kStreamRateHz / kRateDivisor;
inline constexpr uint32_t kResampleDen = kAudioRateHz / kRateDivisor;
inline constexpr uint32_t kStreamChunkPairBytes = 0x10000u;
inline constexpr uint32_t kDiscSectorBytes = 2048u;
inline constexpr uint32_t kStreamSectorsPerPair = kStreamChunkPairBytes / kDiscSectorBytes;
/** The music the reader thread keeps decoded ahead, two seconds. */
inline constexpr size_t kReadAheadFrames = size_t{kStreamRateHz} * 2;
inline constexpr size_t kMusicChunkFrames = 1024;
/** The decoder keeps two past samples for each channel. */
inline constexpr size_t kHistoryPerChannel = 2;

/** The bytes of each half of the stream pair at an offset, zero when too few are left. */
inline uint32_t pair_half_at(uint32_t size, uint32_t off) {
    constexpr uint32_t block_mask = ~(kAdpcmBlockBytes - 1u);
    if (off >= size) {
        return 0;
    }
    const uint32_t avail = std::min<uint32_t>(kStreamChunkPairBytes, size - off);
    return (avail / 2u) & block_mask;
}

/** The source frames of a whole track, which loops after them. */
inline uint64_t track_frames(uint32_t size) {
    uint64_t total = 0;
    uint32_t off = 0;
    for (uint32_t half = pair_half_at(size, off); half != 0; half = pair_half_at(size, off)) {
        total += uint64_t{half / kAdpcmBlockBytes} * kAdpcmSamples;
        off += half * 2u;
    }
    return total;
}

/** Reads and decodes a looping .MSC track, one left and right pair of chunks at a time. */
class MscSource {
  public:
    /** Starts at a source frame of the track on the disc. */
    MscSource(AudioDisc disc, uint32_t lsn, uint32_t size, uint64_t frame)
        : disc_(disc), lsn_(lsn), size_(size), pair_(kStreamChunkPairBytes) {
        const uint64_t total = track_frames(size);
        skip_ = total != 0 ? frame % total : 0;
    }

    /** Appends the next stereo samples. False when the track cannot be read. */
    bool operator()(std::vector<int16_t> &out) {
        while (out.empty()) {
            if (!next_pair(out)) {
                return false;
            }
            const auto drop = std::min<uint64_t>(skip_, out.size() / kChannels);
            out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(drop * kChannels));
            skip_ -= drop;
        }
        return true;
    }

  private:
    /** Sizes the pair at the offset, wrapping to the start of the track when none is left. */
    uint32_t wrap_to_pair() {
        const uint32_t half = pair_half_at(size_, off_);
        if (half != 0) {
            return half;
        }
        off_ = 0;
        left_hist_ = right_hist_ = {};
        return pair_half_at(size_, off_);
    }

    /** Reads one pair from the disc and decodes it. */
    bool next_pair(std::vector<int16_t> &out) {
        const uint32_t half = wrap_to_pair();
        if (half == 0 || disc_.read == nullptr) {
            return false;
        }
        const uint32_t need = (half * 2u + kDiscSectorBytes - 1u) / kDiscSectorBytes;
        const uint32_t count = std::min(need, kStreamSectorsPerPair);
        if (disc_.read(lsn_ + off_ / kDiscSectorBytes, count, pair_.data()) != count) {
            return false;
        }
        decode_pair(half, out);
        off_ += half * 2u;
        return true;
    }

    /** Decodes every left and right block of the pair in the buffer. */
    void decode_pair(uint32_t half, std::vector<int16_t> &out) {
        std::array<int16_t, kAdpcmSamples> left{}, right{};
        for (uint32_t off = 0; off < half; off += kAdpcmBlockBytes) {
            audio_decode_adpcm_block(pair_.data() + off, left.data(), left_hist_[0], left_hist_[1]);
            audio_decode_adpcm_block(pair_.data() + half + off, right.data(), right_hist_[0],
                                     right_hist_[1]);
            for (size_t i = 0; i < kAdpcmSamples; ++i) {
                out.push_back(left[i]);
                out.push_back(right[i]);
            }
        }
    }

    AudioDisc disc_;
    uint32_t lsn_, size_;
    uint32_t off_ = 0;
    uint64_t skip_ = 0;
    std::array<int32_t, kHistoryPerChannel> left_hist_{}, right_hist_{};
    std::vector<uint8_t> pair_;
};

/** The music as the audio thread plays it: the read ahead and the resampler. */
class Music {
  public:
    /** Starts a track at the place that many output frames into it. */
    void open(const AudioDisc &disc, uint32_t lsn, uint32_t size, uint64_t frames) {
        frames_ = frames;
        have_cur_ = false;
        prev_ = cur_ = {};
        resamp_ = static_cast<uint32_t>((frames * kResampleNum) % kResampleDen);
        at_ = have_ = 0;
        if (size < kStreamMinBytes) {
            reader_.open({});
            return;
        }
        auto source =
            std::make_shared<MscSource>(disc, lsn, size, frames * kResampleNum / kResampleDen);
        reader_.open([source](std::vector<int16_t> &out) { return (*source)(out); });
    }

    /** The output frames played since the start of the track. */
    uint64_t frames() const {
        return frames_;
    }

    /** Renders one output frame. With wait set it waits for the reader, else it stays silent. */
    StereoLevel frame(const StereoLevel &gain, bool wait) {
        if (!have_cur_) {
            have_cur_ = next(cur_, wait);
            prev_ = cur_;
        }
        if (!have_cur_) {
            return {};
        }
        const float frac = static_cast<float>(resamp_) / static_cast<float>(kResampleDen);
        const StereoLevel out{blend(prev_[0], cur_[0], frac) * gain.left,
                              blend(prev_[1], cur_[1], frac) * gain.right};
        advance(wait);
        ++frames_;
        return out;
    }

  private:
    using Sample = std::array<int16_t, kChannels>;

    /** Linear blend of two samples at a fraction of the way from prev to cur. */
    static float blend(int16_t prev, int16_t cur, float frac) {
        const auto p = static_cast<float>(prev);
        return p + (static_cast<float>(cur) - p) * frac;
    }

    /** Takes the next source frame from the reader. */
    bool next(Sample &out, bool wait) {
        if (at_ >= have_) {
            chunk_.resize(kMusicChunkFrames * kChannels);
            have_ = reader_.read(chunk_.data(), kMusicChunkFrames, wait);
            at_ = 0;
        }
        if (at_ >= have_) {
            return false;
        }
        out = {chunk_[at_ * kChannels], chunk_[at_ * kChannels + 1]};
        ++at_;
        return true;
    }

    /** Moves the resampler one output frame, pulling source frames as it crosses them. */
    void advance(bool wait) {
        resamp_ += kResampleNum;
        while (resamp_ >= kResampleDen) {
            resamp_ -= kResampleDen;
            prev_ = cur_;
            if (!next(cur_, wait)) {
                cur_ = {};
                return;
            }
        }
    }

    dfs::client::ReadAhead reader_{kReadAheadFrames};
    std::vector<int16_t> chunk_;
    size_t at_ = 0, have_ = 0;
    Sample prev_{}, cur_{};
    uint32_t resamp_ = 0;
    uint64_t frames_ = 0;
    bool have_cur_ = false;
};
} // namespace dfs::client
