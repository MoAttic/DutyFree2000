// SPDX-License-Identifier: GPL-3.0-or-later
// Turns the VAG sounds of the disc into WAV files that a sound program opens, and back into the
// ADPCM the game plays. A sound nobody changed gives the ADPCM of the disc again.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace df::level {

/** The samples that repeat until the game stops the sound, the last one included. */
struct SoundLoop {
    uint32_t first = 0;
    uint32_t last = 0;
    /** Tells whether two loops repeat the same samples. */
    bool operator==(const SoundLoop &) const = default;
};

/** A sound with one channel. */
struct Sound {
    uint32_t rate = 0;
    std::vector<int16_t> samples;
    std::optional<SoundLoop> loop;
    /** What the disc held and the samples do not show. It lies in the private chunk dfHD. */
    std::vector<uint8_t> hidden{};
};

/** Reads a VAG file. Throws std::runtime_error when it is none. */
Sound read_vag(std::span<const uint8_t> file);

/** The VAG file of a sound. A changed sound is encoded anew, and its loop then starts and ends at a
 *  multiple of 28 samples. Throws std::runtime_error when it has no samples or its hidden bytes are
 *  damaged. */
std::vector<uint8_t> write_vag(const Sound &sound);

/** Reads a WAV file. Throws std::runtime_error unless it holds 16 bit PCM with one channel. */
Sound read_wav(std::span<const uint8_t> file);

/** The WAV file of a sound. */
std::vector<uint8_t> write_wav(const Sound &sound);

} // namespace df::level
