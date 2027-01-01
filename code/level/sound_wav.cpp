// SPDX-License-Identifier: GPL-3.0-or-later
// The hidden bytes of a sound are the checksum of its samples, the 64 byte header of its VAG file,
// the filter, shift and flags of each block, the bytes of the blocks that the samples alone would
// give another way, and the blocks after the end of the sound. With them
// the samples of the disc give the same blocks again. Other samples are encoded anew.
#include "sound_wav.h"
#include "bytes.h"
#include "client/snd_adpcm.h"
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace df::level {
namespace {
using dfs::client::AdpcmCoder;
using dfs::client::kAdpcmBlockBytes;
using dfs::client::kAdpcmFilters;
using dfs::client::kAdpcmHeaderBytes;
using dfs::client::kAdpcmMaxShift;
using dfs::client::kAdpcmSamples;

/** The bytes the game drops from the front of a sound, and the fields inside them. */
constexpr size_t kVagHeaderBytes = 64;
constexpr size_t kVagVersion = 4, kVagSize = 12, kVagRate = 16;
constexpr uint32_t kVagVersionNumber = 0x20;
constexpr std::string_view kVagMagic = "VAGp";
/** The flags of a block. */
enum Flag : uint8_t { kEnd = 1, kRepeat = 2, kStart = 4 };
constexpr const char *kDamaged = "The hidden bytes of the sound are damaged";

constexpr size_t kTagBytes = 4;
constexpr std::string_view kHiddenChunk = "dfHD";
constexpr uint32_t kPcm = 1, kSampleBits = 16, kSampleBytes = 2;
/** The bytes of a smpl chunk before its loops, and of a loop. */
constexpr size_t kSamplerBytes = 36, kLoopBytes = 24;

/** The last two samples of a sound. */
struct History {
    int32_t last = 0;
    int32_t before = 0;
};

/** One coded block and how far its samples are from the ones asked for. */
struct Coded {
    std::array<uint8_t, kAdpcmBlockBytes> bytes{};
    int64_t error = 0;
    History history;
};

/** Reads a number of the VAG header, its highest byte first. */
uint32_t big(std::span<const uint8_t> file, size_t at) {
    uint32_t value = 0;
    for (const uint8_t byte : file.subspan(at, sizeof value)) {
        value = value << kBitsOfByte | byte;
    }
    return value;
}

/** Writes a number of the VAG header. */
void put_big(std::vector<uint8_t> &file, size_t at, uint32_t value) {
    for (size_t i = sizeof value; i > 0; --i) {
        file[at + i - 1] = static_cast<uint8_t>(value);
        value >>= kBitsOfByte;
    }
}

/** Codes 28 samples with a filter and shift. Stops early once the error passes the most. */
Coded code(uint8_t head, std::span<const int16_t> samples, History history, int64_t most) {
    constexpr int32_t least_step = -8, most_step = 7, nibble_mask = 15;
    constexpr size_t nibble_bits = 4;
    const AdpcmCoder coder(head);
    Coded out;
    out.bytes[0] = head;
    for (size_t i = 0; i < samples.size() && out.error <= most; ++i) {
        const int32_t wanted = samples[i];
        const int32_t near_step =
            (wanted - coder.guess(history.last, history.before)) / coder.scale;
        int32_t best = 0, sample = 0;
        int64_t error = std::numeric_limits<int64_t>::max();
        for (int32_t step = near_step - 1; step <= near_step + 1; ++step) {
            const int32_t tried = std::clamp(step, least_step, most_step);
            const int32_t given = coder.sample(tried, history.last, history.before);
            const int64_t apart = int64_t{given} - wanted;
            if (apart * apart < error) {
                error = apart * apart;
                best = tried;
                sample = given;
            }
        }
        out.error += error;
        out.bytes[kAdpcmHeaderBytes + i / 2] |=
            static_cast<uint8_t>((best & nibble_mask) << (i % 2 * nibble_bits));
        history = {sample, history.last};
    }
    out.history = history;
    return out;
}

/** Codes 28 samples with the filter and shift that come nearest to them. */
Coded code_best(std::span<const int16_t> samples, History history) {
    constexpr uint8_t filter_bits = 4;
    Coded best;
    best.error = std::numeric_limits<int64_t>::max();
    for (uint8_t filter = 0; filter < kAdpcmFilters; ++filter) {
        for (uint8_t shift = 0; shift <= kAdpcmMaxShift; ++shift) {
            const auto head = static_cast<uint8_t>(filter << filter_bits | shift);
            const Coded tried = code(head, samples, history, best.error);
            if (tried.error < best.error) {
                best = tried;
            }
        }
    }
    return best;
}

/** The 28 samples of a block of the sound. */
std::span<const int16_t> block_of(std::span<const int16_t> samples, size_t block) {
    return samples.subspan(block * kAdpcmSamples, kAdpcmSamples);
}

/** The loop that the flags of the blocks tell. The last block given ends the sound. */
template <class Flags> std::optional<SoundLoop> loop_of(size_t blocks, Flags flags) {
    constexpr uint8_t both = kEnd | kRepeat;
    if (blocks == 0 || (flags(blocks - 1) & both) != both) {
        return std::nullopt;
    }
    size_t first = blocks - 1;
    while (first > 0 && (flags(first) & kStart) == 0) {
        --first;
    }
    return SoundLoop{static_cast<uint32_t>(first * kAdpcmSamples),
                     static_cast<uint32_t>(blocks * kAdpcmSamples - 1)};
}

/** What the hidden bytes hold after their checksum. */
struct Hidden {
    std::span<const uint8_t> header;
    std::span<const uint8_t> heads;   /**< Two bytes for each block. */
    std::span<const uint8_t> repairs; /**< Places among the blocks, each with its byte. */
    std::span<const uint8_t> tail;
};
/** The bytes of a repair: its place and its byte. */
constexpr size_t kRepairBytes = sizeof(uint32_t) + 1;

/** The hidden bytes, or nothing when the sound was changed. */
std::optional<Hidden> trusted(const Sound &sound) {
    std::span<const uint8_t> rest = sound.hidden;
    if (rest.empty()) {
        return std::nullopt;
    }
    std::vector<uint8_t> bytes;
    for (const int16_t sample : sound.samples) {
        append(bytes, static_cast<uint16_t>(sample), kSampleBytes);
    }
    if (take_number(rest) != p4ck::crc32(bytes)) {
        return std::nullopt;
    }
    const size_t blocks = sound.samples.size() / kAdpcmSamples;
    const bool whole = sound.samples.size() % kAdpcmSamples == 0;
    if (!whole || rest.size() < kVagHeaderBytes + blocks * kAdpcmHeaderBytes) {
        throw std::runtime_error(kDamaged);
    }
    Hidden out;
    out.header = take_bytes(rest, kVagHeaderBytes);
    out.heads = take_bytes(rest, blocks * kAdpcmHeaderBytes);
    const uint32_t repairs = take_number(rest);
    out.repairs = take_bytes(rest, size_t{repairs} * kRepairBytes);
    out.tail = rest;
    const auto loop =
        loop_of(blocks, [&](size_t block) { return out.heads[block * kAdpcmHeaderBytes + 1]; });
    return loop == sound.loop ? std::optional(out) : std::nullopt;
}

/** Codes samples with the filter, shift and flags that their blocks had. */
std::vector<uint8_t> coded_again(std::span<const int16_t> samples, std::span<const uint8_t> heads) {
    std::vector<uint8_t> out;
    History history;
    for (size_t at = 0; at < heads.size(); at += kAdpcmHeaderBytes) {
        Coded coded = code(heads[at], block_of(samples, at / kAdpcmHeaderBytes), history, 0);
        if (coded.error != 0) {
            throw std::runtime_error(kDamaged);
        }
        coded.bytes[1] = heads[at + 1];
        history = coded.history;
        append(out, coded.bytes);
    }
    return out;
}

/** The bytes to repair in blocks coded again. At the loudest sample two steps sound the same, and
 *  the disc may hold the other one. */
std::vector<uint8_t> repairs_of(std::span<const uint8_t> again, std::span<const uint8_t> disc) {
    std::vector<uint8_t> out;
    uint32_t count = 0;
    for (size_t at = 0; at < again.size(); ++at) {
        if (again[at] != disc[at]) {
            append(out, static_cast<uint32_t>(at));
            out.push_back(disc[at]);
            ++count;
        }
    }
    std::vector<uint8_t> counted;
    append(counted, count);
    append(counted, out);
    return counted;
}

/** The blocks of a sound of the disc. */
std::vector<uint8_t> old_blocks(const Sound &sound, const Hidden &hidden) {
    std::vector<uint8_t> out = coded_again(sound.samples, hidden.heads);
    for (std::span<const uint8_t> rest = hidden.repairs; !rest.empty();) {
        const uint32_t at = take_number(rest);
        if (at >= out.size()) {
            throw std::runtime_error(kDamaged);
        }
        out[at] = static_cast<uint8_t>(take_number(rest, 1));
    }
    append(out, hidden.tail);
    return out;
}

/** The flags of a block of a new sound. */
uint8_t new_flags(size_t block, size_t blocks, const std::optional<SoundLoop> &loop) {
    const bool last = block + 1 == blocks;
    if (!loop) {
        return last ? kEnd : 0;
    }
    uint8_t flags = kRepeat;
    if (block == loop->first / kAdpcmSamples) {
        flags |= kStart;
    }
    if (last) {
        flags |= kEnd;
    }
    return flags;
}

/** The blocks of a changed sound. */
std::vector<uint8_t> new_blocks(const Sound &sound) {
    std::vector<int16_t> samples = sound.samples;
    if (sound.loop) {
        if (sound.loop->first > sound.loop->last || sound.loop->last >= samples.size()) {
            throw std::runtime_error("The loop of the sound lies outside it");
        }
        samples.resize(size_t{sound.loop->last} + 1);
    }
    const size_t blocks = (samples.size() + kAdpcmSamples - 1) / kAdpcmSamples;
    // The last sample is held to the end of its block, since a fall to zero would be heard.
    samples.resize(blocks * kAdpcmSamples, samples.back());
    std::vector<uint8_t> out;
    History history;
    for (size_t block = 0; block < blocks; ++block) {
        Coded coded = code_best(block_of(samples, block), history);
        coded.bytes[1] = new_flags(block, blocks, sound.loop);
        history = coded.history;
        append(out, coded.bytes);
    }
    return out;
}

/** Appends a chunk of a WAV file, filled up to an even length. */
void put_chunk(std::vector<uint8_t> &out, std::string_view tag, std::span<const uint8_t> data) {
    append(out, tag);
    append(out, static_cast<uint32_t>(data.size()));
    append(out, data);
    if (data.size() % 2 != 0) {
        out.push_back(0);
    }
}

/** The smpl chunk of a loop, which sound programs show and edit. */
std::vector<uint8_t> sampler_of(uint32_t rate, const SoundLoop &loop) {
    constexpr uint32_t second_ns = 1000000000, middle_c = 60;
    std::vector<uint8_t> out;
    // Maker, product, time of a sample, note, its fraction, SMPTE format and offset, loops, extra.
    for (const uint32_t value :
         {0u, 0u, second_ns / std::max(rate, 1u), middle_c, 0u, 0u, 0u, 1u, 0u}) {
        append(out, value);
    }
    // Name, forward, first and last sample, fraction, endless.
    for (const uint32_t value : {0u, 0u, loop.first, loop.last, 0u, 0u}) {
        append(out, value);
    }
    return out;
}

/** Takes a chunk of a WAV file into a sound. Other chunks are passed over. */
void take_chunk(Sound &sound, std::string_view tag, std::span<const uint8_t> data) {
    if (tag == "fmt ") {
        const uint32_t format = take_number(data, kSampleBytes);
        const uint32_t channels = take_number(data, kSampleBytes);
        sound.rate = take_number(data);
        (void)take_bytes(data, sizeof(uint32_t) + kSampleBytes); // The bytes a second and a frame.
        const uint32_t bits = take_number(data, kSampleBytes);
        if (format != kPcm || channels != 1 || bits != kSampleBits) {
            throw std::runtime_error("The WAV file is not 16 bit PCM with one channel");
        }
    } else if (tag == "data") {
        if (data.size() % kSampleBytes != 0) {
            throw std::runtime_error("The WAV file ends inside a sample");
        }
        while (!data.empty()) {
            sound.samples.push_back(static_cast<int16_t>(take_number(data, kSampleBytes)));
        }
    } else if (tag == "smpl" && data.size() >= kSamplerBytes + kLoopBytes) {
        (void)take_bytes(data, kSamplerBytes + 2 * sizeof(uint32_t));
        const uint32_t first = take_number(data);
        sound.loop = SoundLoop{first, take_number(data)};
    } else if (tag == kHiddenChunk) {
        sound.hidden.assign(data.begin(), data.end());
    }
}

/** The text of a tag. */
std::string_view tag_of(std::span<const uint8_t> bytes) {
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}
} // namespace

Sound read_vag(std::span<const uint8_t> file) {
    if (file.size() <= kVagHeaderBytes || tag_of(file.first(kTagBytes)) != kVagMagic ||
        (file.size() - kVagHeaderBytes) % kAdpcmBlockBytes != 0) {
        throw std::runtime_error("The file is no VAG sound");
    }
    Sound out;
    out.rate = big(file, kVagRate);
    const auto body = file.subspan(kVagHeaderBytes);
    std::vector<uint8_t> heads, pcm;
    int32_t last = 0, before = 0;
    size_t at = 0;
    for (uint8_t flags = 0; at < body.size() && (flags & kEnd) == 0; at += kAdpcmBlockBytes) {
        std::array<int16_t, kAdpcmSamples> samples{};
        flags = audio_decode_adpcm_block(&body[at], samples.data(), last, before);
        append(heads, body.subspan(at, kAdpcmHeaderBytes));
        out.samples.insert(out.samples.end(), samples.begin(), samples.end());
        for (const int16_t sample : samples) {
            append(pcm, static_cast<uint16_t>(sample), kSampleBytes);
        }
    }
    out.loop = loop_of(at / kAdpcmBlockBytes,
                       [&](size_t block) { return heads[block * kAdpcmHeaderBytes + 1]; });
    append(out.hidden, p4ck::crc32(pcm));
    append(out.hidden, file.first(kVagHeaderBytes));
    append(out.hidden, heads);
    append(out.hidden, repairs_of(coded_again(out.samples, heads), body.first(at)));
    append(out.hidden, body.subspan(at));
    return out;
}

std::vector<uint8_t> write_vag(const Sound &sound) {
    if (sound.samples.empty()) {
        throw std::runtime_error("The sound has no samples");
    }
    std::vector<uint8_t> out(kVagHeaderBytes);
    const auto hidden = trusted(sound);
    const std::vector<uint8_t> blocks = hidden ? old_blocks(sound, *hidden) : new_blocks(sound);
    if (hidden) {
        std::ranges::copy(hidden->header, out.begin());
    } else {
        std::ranges::copy(kVagMagic, out.begin());
        put_big(out, kVagVersion, kVagVersionNumber);
        put_big(out, kVagSize, static_cast<uint32_t>(blocks.size()));
    }
    put_big(out, kVagRate, sound.rate);
    append(out, blocks);
    return out;
}

Sound read_wav(std::span<const uint8_t> file) {
    std::span<const uint8_t> rest = file;
    const auto riff = tag_of(take_bytes(rest, kTagBytes));
    (void)take_number(rest);
    if (riff != "RIFF" || tag_of(take_bytes(rest, kTagBytes)) != "WAVE") {
        throw std::runtime_error("The file is no WAV file");
    }
    Sound out;
    while (!rest.empty()) {
        const auto tag = tag_of(take_bytes(rest, kTagBytes));
        const uint32_t size = take_number(rest);
        take_chunk(out, tag, take_bytes(rest, size));
        // A chunk of an odd length has a byte behind it, which the last one may lack.
        rest = rest.subspan(std::min<size_t>(rest.size(), size % 2));
    }
    if (out.rate == 0) {
        throw std::runtime_error("The WAV file names no sample rate");
    }
    return out;
}

std::vector<uint8_t> write_wav(const Sound &sound) {
    std::vector<uint8_t> format;
    append(format, kPcm, kSampleBytes);
    append(format, 1, kSampleBytes);
    append(format, sound.rate);
    append(format, sound.rate * kSampleBytes);
    append(format, kSampleBytes, kSampleBytes);
    append(format, kSampleBits, kSampleBytes);
    std::vector<uint8_t> pcm;
    for (const int16_t sample : sound.samples) {
        append(pcm, static_cast<uint16_t>(sample), kSampleBytes);
    }
    std::vector<uint8_t> chunks;
    put_chunk(chunks, "fmt ", format);
    if (sound.loop) {
        put_chunk(chunks, "smpl", sampler_of(sound.rate, *sound.loop));
    }
    if (!sound.hidden.empty()) {
        put_chunk(chunks, kHiddenChunk, sound.hidden);
    }
    put_chunk(chunks, "data", pcm);
    std::vector<uint8_t> out;
    constexpr std::string_view riff = "RIFF", wave = "WAVE";
    append(out, riff);
    append(out, static_cast<uint32_t>(chunks.size() + wave.size()));
    append(out, wave);
    append(out, chunks);
    return out;
}

} // namespace df::level
