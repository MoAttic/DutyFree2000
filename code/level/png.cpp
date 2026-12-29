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
/** The chunk of Picture::hidden. Its letters say optional, private and not safe to copy. */
constexpr std::string_view kHiddenChunk = "dfHD";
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

/** Throws unless both sides of a picture are from 1 to the most. */
void require_sides(const Picture &picture) {
    const bool sized = picture.width > 0 && picture.height > 0;
    require(sized && picture.width <= kMaxSide && picture.height <= kMaxSide,
            "The PNG file has a side of 0 or above 1024 pixels");
}

/** Reads the header chunk into the size of the picture. */
Picture read_header(const Chunk &header) {
    require(header.type == "IHDR" && header.data.size() == kHeaderBytes, kBroken);
    require(std::ranges::equal(header.data.subspan(kHeaderTail), kRgba8),
            "The PNG file is not RGBA with 8 bits a channel and no interlace");
    Picture out;
    out.width = word(header.data);
    out.height = word(header.data.subspan(kWordBytes));
    require_sides(out);
    return out;
}

/** Appends a number, its highest byte first. */
void put_word(std::vector<uint8_t> &out, uint32_t value) {
    for (size_t i = kWordBytes; i > 0; --i) {
        out.push_back(static_cast<uint8_t>(value >> (kByteBits * (i - 1))));
    }
}

/** Appends a chunk with its length and checksum. */
void put_chunk(std::vector<uint8_t> &out, std::string_view type, std::span<const uint8_t> data) {
    put_word(out, static_cast<uint32_t>(data.size()));
    const size_t typed = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    put_word(out, p4ck::crc32(std::span<const uint8_t>(out).subspan(typed)));
}

/** The checksum at the end of a zlib stream. */
uint32_t adler32(std::span<const uint8_t> bytes) {
    constexpr uint32_t kModulus = 65521, kHighShift = 16;
    uint32_t low = 1, high = 0;
    for (const uint8_t byte : bytes) {
        low = (low + byte) % kModulus;
        high = (high + low) % kModulus;
    }
    return high << kHighShift | low;
}

/** A zlib stream of stored blocks. */
std::vector<uint8_t> store(std::span<const uint8_t> bytes) {
    constexpr size_t kBlockBytes = 65535;
    // Deflate with a window of 32 KiB, no preset dictionary and the fastest level.
    constexpr std::array<uint8_t, 2> kZlibStart = {0x78, 0x01};
    std::vector<uint8_t> out(kZlibStart.begin(), kZlibStart.end());
    for (size_t at = 0; at < bytes.size();) {
        const size_t size = std::min(bytes.size() - at, kBlockBytes);
        out.push_back(at + size == bytes.size() ? 1 : 0);
        for (const size_t half : {size, ~size}) {
            out.push_back(static_cast<uint8_t>(half));
            out.push_back(static_cast<uint8_t>(half >> kByteBits));
        }
        const auto block = bytes.subspan(at, size);
        out.insert(out.end(), block.begin(), block.end());
        at += size;
    }
    put_word(out, adler32(bytes));
    return out;
}
} // namespace

std::vector<uint8_t> encode(const Picture &picture) {
    require_sides(picture);
    const size_t line = size_t{picture.width} * kPixelBytes;
    require(picture.rgba.size() == line * picture.height, "The pixels do not fill the picture");
    std::vector<uint8_t> header;
    put_word(header, picture.width);
    put_word(header, picture.height);
    header.insert(header.end(), kRgba8.begin(), kRgba8.end());
    std::vector<uint8_t> lines;
    for (size_t y = 0; y < picture.height; ++y) {
        const auto row = std::span<const uint8_t>(picture.rgba).subspan(y * line, line);
        lines.push_back(kNone);
        lines.insert(lines.end(), row.begin(), row.end());
    }
    std::vector<uint8_t> out(kSignature.begin(), kSignature.end());
    put_chunk(out, "IHDR", header);
    if (!picture.hidden.empty()) {
        put_chunk(out, kHiddenChunk, picture.hidden);
    }
    put_chunk(out, "IDAT", store(lines));
    put_chunk(out, "IEND", {});
    return out;
}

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
        } else if (chunk.type == kHiddenChunk) {
            out.hidden.assign(chunk.data.begin(), chunk.data.end());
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
