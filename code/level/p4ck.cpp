// SPDX-License-Identifier: GPL-3.0-or-later
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <utility>

extern "C" {
#include "codecs/puff.h"
}

namespace df::p4ck {
namespace {

constexpr std::string_view kMagic = "P4CK";
constexpr const char *kBadDirectory = "Invalid P4CK directory";
constexpr const char *kBadEntry = "Invalid P4CK entry";
constexpr const char *kBadStream = "Invalid compressed P4CK entry";
constexpr size_t kHeaderBytes = 12;
constexpr size_t kEntryBytes = 60;
constexpr size_t kNameBytes = 48;
constexpr size_t kMaxDirectory = 8UL * 1024UL * 1024UL;

/** Byte positions of the fields of the pack header and of a directory entry. */
enum Field {
    kDirStart = 4,
    kDirLength = 8,
    kEntryOffset = 48,
    kEntryUnpacked = 52,
    kEntryCompressed = 56
};

/** The fixed parts of a gzip stream. */
enum Gzip {
    kGzipHeaderBytes = 10,
    kGzipTrailerBytes = 8,
    kGzipMagic0 = 0x1f,
    kGzipMagic1 = 0x8b,
    kGzipDeflate = 8,
    kGzipHeaderCrc = 2,
    kGzipExtra = 4,
    kGzipName = 8,
    kGzipComment = 16,
    kGzipReserved = 0xe0,
    kGzipFlagAt = 3,
    kGzipExtraLengthBytes = 2
};

constexpr uint32_t kByteBits = 8;
constexpr uint32_t kByteMask = 0xffu;
constexpr uint32_t kCrcPolynomial = 0xedb88320u;

/** The size type of puff, which differs between platforms. */
template <class Size>
Size size_type_of(int (*)(unsigned char *, Size *, const unsigned char *, Size *));
using PuffSize = decltype(size_type_of(&puff));

/** The little endian word at a position of the bytes. */
uint32_t word(const uint8_t *bytes) {
    uint32_t value = 0;
    for (uint32_t i = 0; i < sizeof value; ++i) {
        value |= static_cast<uint32_t>(bytes[i]) << (i * kByteBits);
    }
    return value;
}

/** The bytes of a disc sector and of a quadword, and the most files the game takes. */
constexpr uint64_t kSectorBytes = 2048, kQuadBytes = 16;
constexpr size_t kMostPlanned = 0x3c000 / kEntryBytes;

/** Writes a little endian word at a position of the bytes. */
void put_word(std::vector<uint8_t> &bytes, size_t at, uint32_t value) {
    for (uint32_t i = 0; i < sizeof value; ++i) {
        bytes[at + i] = static_cast<uint8_t>(value >> (i * kByteBits));
    }
}

/** The first multiple of a step at or after a position. Throws when a pack cannot reach it. */
uint32_t start_after(uint64_t at, uint64_t step) {
    const uint64_t start = (at + step - 1) / step * step;
    if (!std::in_range<uint32_t>(start)) {
        throw std::runtime_error("The new pack is too large");
    }
    return static_cast<uint32_t>(start);
}

/** Decodes one directory entry whose data must end before the directory. */
Entry parse_entry(const uint8_t *record, uint32_t directory_start) {
    const void *nul = std::memchr(record, 0, kNameBytes);
    Entry entry;
    entry.offset = word(record + kEntryOffset);
    entry.unpacked = word(record + kEntryUnpacked);
    const uint32_t compressed = word(record + kEntryCompressed);
    entry.compressed = compressed != 0;
    entry.stored = entry.compressed ? compressed : entry.unpacked;
    const size_t length = nul ? static_cast<size_t>(static_cast<const uint8_t *>(nul) - record) : 0;
    const bool overlaps = entry.stored > 0 && entry.offset < kHeaderBytes;
    const bool outside = static_cast<uint64_t>(entry.offset) + entry.stored > directory_start;
    if (length == 0 || outside || overlaps) {
        throw std::runtime_error(kBadEntry);
    }
    entry.name.assign(reinterpret_cast<const char *>(record), length);
    return entry;
}

/** The position after a zero terminated header field that starts at a position. */
size_t skip_text(std::span<const uint8_t> stream, size_t at) {
    while (at < stream.size() && stream[at] != 0) {
        ++at;
    }
    return at + 1;
}

/** The position of the deflate data of a gzip stream, after its optional header fields. */
size_t deflate_start(std::span<const uint8_t> stream) {
    const bool sized = stream.size() >= kGzipHeaderBytes + kGzipTrailerBytes;
    if (!sized) {
        throw std::runtime_error(kBadStream);
    }
    const bool gzip = stream[0] == kGzipMagic0 && stream[1] == kGzipMagic1;
    const bool deflated = stream[2] == kGzipDeflate;
    const bool reserved = (stream[kGzipFlagAt] & kGzipReserved) != 0;
    if (!gzip || !deflated || reserved) {
        throw std::runtime_error(kBadStream);
    }
    const uint8_t flags = stream[kGzipFlagAt];
    size_t at = kGzipHeaderBytes;
    if (flags & kGzipExtra) {
        at +=
            kGzipExtraLengthBytes + (stream[at] | static_cast<size_t>(stream[at + 1]) << kByteBits);
    }
    if (flags & kGzipName) {
        at = skip_text(stream, at);
    }
    if (flags & kGzipComment) {
        at = skip_text(stream, at);
    }
    if (flags & kGzipHeaderCrc) {
        at += kGzipHeaderCrc;
    }
    if (at + kGzipTrailerBytes > stream.size()) {
        throw std::runtime_error(kBadStream);
    }
    return at;
}

} // namespace

bool is_pack(std::span<const uint8_t> head) {
    return head.size() >= kMagic.size() &&
           std::memcmp(head.data(), kMagic.data(), kMagic.size()) == 0;
}

std::vector<Entry> directory(const Reader &read, size_t size) {
    if (size < kHeaderBytes) {
        throw std::runtime_error(kBadDirectory);
    }
    const auto header = read(0, kHeaderBytes);
    if (header.size() != kHeaderBytes || !is_pack(header)) {
        throw std::runtime_error(kBadDirectory);
    }
    const uint32_t start = word(&header[kDirStart]);
    const uint32_t length = word(&header[kDirLength]);
    const bool outside = start < kHeaderBytes || static_cast<uint64_t>(start) + length != size;
    if (outside || length > kMaxDirectory || length % kEntryBytes != 0) {
        throw std::runtime_error(kBadDirectory);
    }
    const auto records = read(start, length);
    if (records.size() != length) {
        throw std::runtime_error(kBadDirectory);
    }
    std::vector<Entry> entries;
    for (size_t at = 0; at < records.size(); at += kEntryBytes) {
        entries.push_back(parse_entry(&records[at], start));
    }
    return entries;
}

Plan plan(std::span<const Planned> files, Held held) {
    const uint64_t step = held == Held::OnDisc ? kSectorBytes : kQuadBytes;
    if (files.size() > kMostPlanned) {
        throw std::runtime_error("The new pack holds too many files");
    }
    Plan out;
    out.directory.resize(files.size() * kEntryBytes);
    uint32_t at = start_after(kHeaderBytes, step);
    for (size_t i = 0; i < files.size(); ++i) {
        const Planned &file = files[i];
        if (file.name.empty() || file.name.size() >= kNameBytes) {
            throw std::runtime_error("The new pack cannot hold the name " + file.name);
        }
        const size_t record = i * kEntryBytes;
        std::memcpy(&out.directory[record], file.name.data(), file.name.size());
        put_word(out.directory, record + kEntryOffset, at);
        put_word(out.directory, record + kEntryUnpacked, file.size);
        out.offsets.push_back(at);
        at = start_after(uint64_t{at} + file.size, step);
    }
    out.directory_at = at;
    // The end of the pack is checked by the same rule as the start of a file.
    (void)start_after(uint64_t{at} + out.directory.size(), step);
    out.size = at + static_cast<uint32_t>(out.directory.size());
    out.header.assign(kMagic.begin(), kMagic.end());
    out.header.resize(kHeaderBytes);
    put_word(out.header, kDirStart, at);
    put_word(out.header, kDirLength, static_cast<uint32_t>(out.directory.size()));
    return out;
}

uint32_t crc32(std::span<const uint8_t> bytes) {
    std::array<uint32_t, 1u << kByteBits> table{};
    for (uint32_t i = 0; i < table.size(); ++i) {
        uint32_t value = i;
        for (uint32_t bit = 0; bit < kByteBits; ++bit) {
            value = (value & 1u) ? kCrcPolynomial ^ (value >> 1) : value >> 1;
        }
        table[i] = value;
    }
    uint32_t crc = ~0u;
    for (const uint8_t byte : bytes) {
        crc = table[(crc ^ byte) & kByteMask] ^ (crc >> kByteBits);
    }
    return ~crc;
}

std::vector<uint8_t> inflate(std::span<const uint8_t> deflated, size_t unpacked) {
    std::vector<uint8_t> out(unpacked + 1);
    // Both sizes are bounded by the caller, so they fit the narrow type too.
    auto produced = static_cast<PuffSize>(out.size());
    auto consumed = static_cast<PuffSize>(deflated.size());
    const PuffSize available = consumed;
    const int status = puff(out.data(), &produced, deflated.data(), &consumed);
    if (status != 0 || produced != unpacked || consumed != available) {
        throw std::runtime_error(kBadStream);
    }
    out.resize(unpacked);
    return out;
}

std::vector<uint8_t> file(const Reader &read, const std::vector<Entry> &entries,
                          std::string_view name, size_t most) {
    const auto found = std::find_if(entries.begin(), entries.end(),
                                    [&](const Entry &entry) { return entry.name == name; });
    if (found == entries.end()) {
        throw std::runtime_error("The pack holds no " + std::string(name));
    }
    if (found->stored > most || found->unpacked > most) {
        throw std::runtime_error("Too large: " + std::string(name));
    }
    return unpack(read(found->offset, found->stored), *found);
}

std::vector<uint8_t> unpack(std::vector<uint8_t> stored, const Entry &entry) {
    if (stored.size() != entry.stored) {
        throw std::runtime_error(kBadEntry);
    }
    if (!entry.compressed) {
        return stored;
    }
    const size_t start = deflate_start(stored);
    const std::span<const uint8_t> stream(stored);
    std::vector<uint8_t> out =
        inflate(stream.subspan(start, stored.size() - start - kGzipTrailerBytes), entry.unpacked);
    const uint8_t *trailer = stored.data() + stored.size() - kGzipTrailerBytes;
    if (word(trailer) != crc32(out) || word(trailer + sizeof(uint32_t)) != entry.unpacked) {
        throw std::runtime_error(kBadStream);
    }
    return out;
}

} // namespace df::p4ck
