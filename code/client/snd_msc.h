// SPDX-License-Identifier: GPL-3.0-or-later
// The .MSC tracks of the disc: stereo at 44.1 kHz in pairs of chunks, the left one before the
// right one. The setup turns them into the Ogg files of the pack. A run on a bare disc image, which
// has no pack, plays them.
#pragma once
#include "snd_adpcm.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace dfs::client {
inline constexpr uint32_t kStreamRateHz = 44100;
inline constexpr uint32_t kStreamChunkPairBytes = 0x10000u;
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

/** Decodes a .MSC track, one left and right pair of chunks at a time. */
class MscDecoder {
  public:
    /** Reads bytes of the track at an offset into a buffer of kStreamChunkPairBytes. It throws when
     *  it cannot. */
    using Read = std::function<void(uint32_t off, uint32_t bytes, uint8_t *dst)>;

    MscDecoder(Read read, uint32_t size)
        : read_(std::move(read)), size_(size), pair_(kStreamChunkPairBytes) {}

    /** Appends the next pair as interleaved stereo. False at the end of the track. */
    bool next(std::vector<int16_t> &out) {
        const uint32_t half = pair_half_at(size_, off_);
        if (half == 0) {
            return false;
        }
        read_(off_, half * 2u, pair_.data());
        std::array<int16_t, kAdpcmSamples> left{}, right{};
        for (uint32_t at = 0; at < half; at += kAdpcmBlockBytes) {
            audio_decode_adpcm_block(pair_.data() + at, left.data(), left_hist_[0], left_hist_[1]);
            audio_decode_adpcm_block(pair_.data() + half + at, right.data(), right_hist_[0],
                                     right_hist_[1]);
            for (size_t i = 0; i < kAdpcmSamples; ++i) {
                out.push_back(left[i]);
                out.push_back(right[i]);
            }
        }
        off_ += half * 2u;
        return true;
    }

  private:
    Read read_;
    uint32_t size_, off_ = 0;
    std::array<int32_t, kHistoryPerChannel> left_hist_{}, right_hist_{};
    std::vector<uint8_t> pair_;
};
} // namespace dfs::client
