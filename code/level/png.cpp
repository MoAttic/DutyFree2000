// SPDX-License-Identifier: GPL-3.0-or-later
#include "png.h"
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>

namespace df::png {
namespace {
constexpr std::array<uint8_t, 8> kSignature = {137, 80, 78, 71, 13, 10, 26, 10};
constexpr size_t kWordBytes = 4, kPixelBytes = 4;
constexpr uint32_t kByteBits = 8;
/** The type, and then the depth, the color type, the packing, the filter and the interlace. */
constexpr size_t kHeaderBytes = 13, kHeaderTail = 8;
constexpr std::array<uint8_t, kHeaderBytes - kHeaderTail> kRgba8 = {8, 6, 0, 0, 0};
/** The header and the checksum that a zlib stream has around its deflate data. */
constexpr size_t kZlibHeader = 2, kZlibTrailer = 4;
constexpr const char *kBroken = "The PNG file is broken";
/** The filters of a line. */
enum Filter : uint8_t { kNone, kSub, kUp, kAverage, kPaeth };

/** Throws unless a fact of the file holds. */
void require(bool fact, const char *text) {
    if (!fact) {
        throw std::runtime_error(text);
    }
}

/** Reads a number, its highest byte first. */
uint32_t word(std::span<const uint8_t> bytes) {
    uint32_t value = 0;
    for (size_t i = 0; i < kWordBytes; ++i) {
        value = value << kByteBits | bytes[i];
    }
    return value;
}

/** One checked chunk of a file. */
struct Chunk {
    std::string_view type;
    std::span<const uint8_t> data;
};

/** Takes the next chunk off the front of the file. */
Chunk take_chunk(std::span<const uint8_t> &file) {
    constexpr size_t around = 3 * kWordBytes;
    require(file.size() >= around, kBroken);
    const size_t length = word(file);
    require(length <= file.size() - around, kBroken);
    const auto typed = file.subspan(kWordBytes, kWordBytes + length);
    require(p4ck::crc32(typed) == word(file.subspan(2 * kWordBytes + length)), kBroken);
    file = file.subspan(around + length);
    return {{reinterpret_cast<const char *>(typed.data()), kWordBytes}, typed.subspan(kWordBytes)};
}

/** The neighbor whose value lies nearest to left plus up less corner. */
uint8_t paeth(int left, int up, int corner) {
    const int guess = left + up - corner;
    const int by_left = std::abs(guess - left), by_up = std::abs(guess - up);
    const int by_corner = std::abs(guess - corner);
    if (by_left <= by_up && by_left <= by_corner) {
        return static_cast<uint8_t>(left);
    }
    return static_cast<uint8_t>(by_up <= by_corner ? up : corner);
}

/** What a filter guessed for a byte from the bytes left of it, above it and above left. */
uint8_t guessed(uint8_t filter, uint8_t left, uint8_t up, uint8_t corner) {
    switch (filter) {
    case kNone:
        return 0;
    case kSub:
        return left;
    case kUp:
        return up;
    case kAverage:
        return static_cast<uint8_t>((left + up) / 2);
    case kPaeth:
        return paeth(left, up, corner);
    default:
        throw std::runtime_error(kBroken);
    }
}

/** Undoes the filter of every line. Each line of raw starts with the number of its filter. */
void unfilter(std::span<const uint8_t> raw, Picture &out) {
    const size_t line = size_t{out.width} * kPixelBytes;
    for (size_t y = 0; y < out.height; ++y) {
        const auto in = raw.subspan(y * (line + 1), line + 1);
        uint8_t *const row = &out.rgba[y * line];
        for (size_t x = 0; x < line; ++x) {
            const uint8_t left = x >= kPixelBytes ? row[x - kPixelBytes] : uint8_t{0};
            const uint8_t up = y > 0 ? out.rgba[(y - 1) * line + x] : uint8_t{0};
            const bool inner = x >= kPixelBytes && y > 0;
            const uint8_t corner = inner ? out.rgba[(y - 1) * line + x - kPixelBytes] : uint8_t{0};
            row[x] = static_cast<uint8_t>(in[x + 1] + guessed(in[0], left, up, corner));
        }
    }
}

/** Reads the header chunk into the size of the picture. */
Picture read_header(const Chunk &header) {
    require(header.type == "IHDR" && header.data.size() == kHeaderBytes, kBroken);
    require(std::ranges::equal(header.data.subspan(kHeaderTail), kRgba8),
            "The PNG file is not RGBA with 8 bits a channel and no interlace");
    Picture out{word(header.data), word(header.data.subspan(kWordBytes)), {}};
    const bool sized = out.width > 0 && out.height > 0;
    require(sized && out.width <= kMaxSide && out.height <= kMaxSide,
            "The PNG file has a side of 0 or above 1024 pixels");
    return out;
}
} // namespace

Picture decode(std::span<const uint8_t> file) {
    require(file.size() >= kSignature.size() &&
                std::ranges::equal(file.first(kSignature.size()), kSignature),
            "The file is no PNG file");
    file = file.subspan(kSignature.size());
    Picture out = read_header(take_chunk(file));
    std::vector<uint8_t> packed;
    for (Chunk chunk = take_chunk(file); chunk.type != "IEND"; chunk = take_chunk(file)) {
        if (chunk.type == "IDAT") {
            packed.insert(packed.end(), chunk.data.begin(), chunk.data.end());
        }
    }
    require(packed.size() > kZlibHeader + kZlibTrailer, kBroken);
    const size_t line = size_t{out.width} * kPixelBytes;
    const auto deflated = std::span<const uint8_t>(packed).subspan(
        kZlibHeader, packed.size() - kZlibHeader - kZlibTrailer);
    const std::vector<uint8_t> raw = p4ck::inflate(deflated, (line + 1) * out.height);
    out.rgba.resize(line * out.height);
    unfilter(raw, out);
    return out;
}

} // namespace df::png
