// SPDX-License-Identifier: GPL-3.0-or-later
// The ADPCM blocks of the PS2 sound chip. The mixer plays them and the pack converts them to WAV.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace dfs::client {
/** The source samples one 16 byte SPU2 ADPCM block decodes to. */
inline constexpr uint8_t kAdpcmSamples = 28;
/** The bytes of one SPU2 ADPCM block. */
inline constexpr uint32_t kAdpcmBlockBytes = 16;
/** The bytes of a block before its samples: the filter and shift, then the flags. */
inline constexpr size_t kAdpcmHeaderBytes = 2;
/** The filters a block can name. */
inline constexpr uint8_t kAdpcmFilters = 5;
/** The largest shift a block can name. */
inline constexpr uint8_t kAdpcmMaxShift = 12;
/** The smallest and the largest sample. */
inline constexpr int32_t kAdpcmMin = -32768, kAdpcmMax = 32767;

/** The filter and shift of a block, as the chip reads its first byte. */
struct AdpcmCoder {
    int32_t last_weight = 0;   /**< The weight of the last sample. */
    int32_t before_weight = 0; /**< The weight of the sample before it. */
    int32_t scale = 1;         /**< The value of one step of a nibble. */

    /** Reads the first byte of a block. */
    explicit constexpr AdpcmCoder(uint8_t head) {
        constexpr std::array<int32_t, kAdpcmFilters> lasts = {0, 60, 115, 98, 122};
        constexpr std::array<int32_t, kAdpcmFilters> befores = {0, 0, -52, -55, -60};
        constexpr uint8_t low = 0x0f, bits = 4, odd_shift = 9;
        const uint8_t shift = head & low;
        const uint8_t filter = head >> bits;
        if (filter < kAdpcmFilters) {
            last_weight = lasts[filter];
            before_weight = befores[filter];
        }
        scale = 1 << (kAdpcmMaxShift - (shift > kAdpcmMaxShift ? odd_shift : shift));
    }
    /** What the last two samples let the chip expect. */
    constexpr int32_t guess(int32_t last, int32_t before) const {
        constexpr int32_t weight_bits = 6;
        return (last * last_weight + before * before_weight) >> weight_bits;
    }
    /** The sample that a step from -8 to 7 gives after the last two samples. */
    constexpr int32_t sample(int32_t step, int32_t last, int32_t before) const {
        return std::clamp(step * scale + guess(last, before), kAdpcmMin, kAdpcmMax);
    }
};
} // namespace dfs::client

/**
 * Decodes one 16 byte PS2 SPU2 ADPCM block into 28 signed 16 bit samples and returns the block's
 * flag byte.
 */
inline uint8_t audio_decode_adpcm_block(const uint8_t *blk, int16_t out[28], int32_t &hist1,
                                        int32_t &hist2) {
    constexpr uint8_t low = 0x0f, bits = 4;
    constexpr int32_t sign = 8, range = 16;
    const dfs::client::AdpcmCoder coder(blk[0]);
    for (size_t i = 0; i < dfs::client::kAdpcmSamples; ++i) {
        const uint8_t packed = blk[dfs::client::kAdpcmHeaderBytes + i / 2];
        const int32_t nibble = i % 2 == 0 ? packed & low : packed >> bits;
        const int32_t sample = coder.sample(nibble >= sign ? nibble - range : nibble, hist1, hist2);
        hist2 = hist1;
        hist1 = sample;
        out[i] = static_cast<int16_t>(sample);
    }
    return blk[1];
}
