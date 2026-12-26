// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "codecs/LzmaDec.h"
extern "C" {
#include "codecs/puff.h"
}
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace chd {
using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;
constexpr unsigned frame = 2448, mainBytes = 2352;

inline void check(bool ok) {
    if (!ok)
        throw std::runtime_error("Invalid CHD. Select a complete standalone CD image.");
}

inline uint64_t be(View data, size_t pos, unsigned count) {
    check(pos <= data.size() && count <= data.size() - pos);
    uint64_t value = 0;
    for (unsigned i = 0; i < count; ++i)
        value = (value << 8) | data[pos + i];
    return value;
}

struct Bits {
    View data;
    size_t pos = 0;

    unsigned take(unsigned n) {
        check(n <= 32 && pos + n <= data.size() * 8);
        unsigned value = 0;
        for (; n; --n, ++pos)
            value = value * 2 + ((data[pos / 8] >> (7 - pos % 8)) & 1);
        return value;
    }
};

// CHD assigns the longest codes first. A length of one escapes a run.
struct Tree {
    unsigned lengths[16]{}, codes[16]{};

    explicit Tree(Bits &bits) {
        for (unsigned i = 0; i < 16;) {
            unsigned n = bits.take(4), count = 1;
            if (n == 1) {
                n = bits.take(4);
                if (n != 1)
                    count = 3 + bits.take(4);
            }
            check(n <= 8 && count <= 16 - i);
            std::fill_n(lengths + i, count, n);
            i += count;
        }
        unsigned code = 0;
        for (unsigned n = 8; n; --n) {
            for (unsigned i = 0; i < 16; ++i)
                if (lengths[i] == n)
                    codes[i] = code++;
            check(code <= (1u << n) && (n == 1 || !(code & 1)));
            code >>= 1;
        }
    }

    unsigned symbol(Bits &bits) const {
        unsigned code = 0;
        for (unsigned n = 1; n <= 8; ++n) {
            code = code * 2 + bits.take(1);
            for (unsigned i = 0; i < 16; ++i)
                if (lengths[i] == n && codes[i] == code)
                    return i;
        }
        throw std::runtime_error("Invalid CHD map. Select a complete CD image.");
    }
};

struct Hunk {
    uint64_t offset;
    unsigned size, codec;
};
constexpr unsigned raw = 4, mini = 5;

inline void compressedMap(std::vector<Hunk> &map, View header, View stream, unsigned size) {
    Bits bits{stream};
    Tree tree(bits);
    unsigned last = 0;
    for (size_t i = 0; i < map.size();) {
        unsigned type = tree.symbol(bits), count = 1;
        if (type == 7 || type == 8) {
            count = 3;
            if (type == 8)
                count += 16 + 16 * tree.symbol(bits);
            count += tree.symbol(bits);
        } else
            last = type;
        check(count <= map.size() - i);
        while (count--)
            map[i++].codec = last;
    }
    uint64_t next = be(header, 4, 6), self = 0;
    unsigned crc = 0xffff;
    auto field = [&](uint64_t value, unsigned bytes) {
        while (bytes) {
            crc ^= static_cast<unsigned>((value >> (8 * --bytes)) & 255) << 8;
            for (int j = 0; j < 8; ++j)
                crc = ((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0)) & 0xffff;
        }
    };
    for (size_t i = 0; i < map.size(); ++i) {
        auto &h = map[i];
        if (h.codec <= raw) {
            h.size = h.codec == raw ? size : bits.take(header[12]);
            check(h.size && h.size <= size);
            h.offset = next;
            next += h.size;
            field(h.codec, 1);
            field(h.size, 3);
            field(h.offset, 6);
            field(bits.take(16), 2);
        } else {
            // Collapse references as we go. Parent images are not standalone.
            check(h.codec == 5 || h.codec == 9 || h.codec == 10);
            if (h.codec == 5)
                self = bits.take(header[13]);
            if (h.codec == 10)
                ++self;
            check(self < i);
            field(5, 1);
            field(0, 3);
            field(self, 6);
            field(0, 2);
            h = map[static_cast<size_t>(self)];
        }
    }
    check(crc == be(header, 10, 2));
}

/** Names the size type in the signature of puff. It is 32 bits wide on Windows and 64 on Linux. */
template <class Size>
Size sizeTypeOf(int (*inflate)(unsigned char *, Size *, const unsigned char *, Size *));
using PuffSize = decltype(sizeTypeOf(&puff));

inline void decode(View src, Bytes &dest, bool lzma) {
    if (lzma) {
        // MAME uses raw LZMA1 with lc=3, lp=0, pb=2 and no end marker.
        // Each stream starts with an empty dictionary bounded by one hunk.
        const Byte props[]{0x5d, 0, 0, 16, 0};
        const ISzAlloc alloc{[](ISzAllocPtr, size_t n) { return std::malloc(n); },
                             [](ISzAllocPtr, void *p) { std::free(p); }};
        SizeT in = src.size(), out = dest.size();
        ELzmaStatus status;
        check(LzmaDecode(dest.data(), &out, src.data(), &in, props, sizeof props, LZMA_FINISH_END,
                         &status, &alloc) == SZ_OK &&
              in == src.size() && out == dest.size() &&
              (status == LZMA_STATUS_MAYBE_FINISHED_WITHOUT_MARK ||
               status == LZMA_STATUS_FINISHED_WITH_MARK));
    } else {
        // Both sizes are bounded by one hunk, so they fit the narrow type too.
        auto in = static_cast<PuffSize>(src.size());
        auto out = static_cast<PuffSize>(dest.size());
        check(puff(dest.data(), &out, src.data(), &in) == 0 && in == src.size() &&
              out == dest.size());
    }
}

struct Track {
    unsigned first, count, offset;
};

class Image {
    std::ifstream input;
    uint64_t length;
    unsigned size, frames;
    Track data{};
    std::vector<Hunk> map;
    std::array<unsigned, 4> codecs{};

    Bytes read(uint64_t at, unsigned n) {
        check(at <= length && n <= length - at);
        Bytes bytes(n);
        input.seekg(static_cast<std::streamoff>(at));
        input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(n));
        return bytes;
    }

    Track track(uint64_t at, unsigned total) {
        unsigned first = 0;
        for (unsigned i = 0; at && i < 256; ++i) {
            auto atOfRecord = at;
            auto meta = read(at, 16);
            at = be(meta, 8, 8);
            auto tag = be(meta, 0, 4);
            if (tag != 0x43485452 && tag != 0x43485432)
                continue; // CHTR, CHT2
            auto n = static_cast<unsigned>(be(meta, 5, 3));
            check(n && n <= 4096);
            auto payload = read(atOfRecord + 16, n);
            std::string_view text(reinterpret_cast<const char *>(payload.data()), n);
            auto field = [&](std::string_view key) {
                auto pos = text.find(key);
                check(pos != text.npos);
                auto part = text.substr(pos + key.size());
                return part.substr(0, part.find_first_of(" \0", 0, 2));
            };
            auto number = [&](std::string_view key) {
                auto token = field(key);
                unsigned value = 0;
                auto end = token.data() + token.size();
                auto r = std::from_chars(token.data(), end, value);
                check(r.ec == std::errc{} && r.ptr == end);
                return value;
            };
            auto type = field(" TYPE:");
            auto count = number(" FRAMES:");
            check(first < total && count && count <= total - first);
            if (type == "AUDIO") {
                first += (count + 3) & ~3u;
                continue;
            }
            unsigned offset = 0;
            if (type == "MODE1_RAW")
                offset = 16;
            else if (type == "MODE2_RAW")
                offset = 24;
            else if (type == "MODE2" || type == "MODE2_FORM_MIX")
                offset = 8;
            else
                check(type == "MODE1" || type == "MODE2_FORM1");
            unsigned gap = 0;
            if (tag == 0x43485432 && field(" PGTYPE:").starts_with("V"))
                gap = number(" PREGAP:");
            check(gap < count);
            return {first + gap, count - gap, offset};
        }
        throw std::runtime_error("No CHD data track. Select a CD with ISO9660 data.");
    }

    void v4Map(std::vector<Hunk> &hunks) {
        auto entries = read(108, static_cast<unsigned>(hunks.size() * 16));
        for (size_t i = 0; i < hunks.size(); ++i) {
            View entry = View(entries).subspan(i * 16, 16);
            auto off = be(entry, 0, 8);
            unsigned bytes = static_cast<unsigned>(be(entry, 12, 2)) | (unsigned(entry[14]) << 16);
            switch (entry[15] & 15) {
            case 1:
                check(bytes && bytes <= size);
                hunks[i] = {off, bytes, 0};
                break;
            case 2:
                hunks[i] = {off, size, raw};
                break;
            case 3:
                hunks[i] = {off, 0, mini};
                break;
            case 4:
                check(off < i);
                hunks[i] = hunks[static_cast<size_t>(off)];
                break;
            default:
                check(false);
            }
        }
    }

    void v5Map(std::vector<Hunk> &hunks, uint64_t at) {
        check(at >= 124);
        if (!codecs[0]) {
            auto entries = read(at, static_cast<unsigned>(hunks.size() * 4));
            for (size_t i = 0; i < hunks.size(); ++i) {
                auto index = be(entries, i * 4, 4);
                hunks[i] = index ? Hunk{index * size, size, raw} : Hunk{0, 0, mini};
            }
            return;
        }
        auto head = read(at, 16);
        auto bytes = static_cast<unsigned>(be(head, 0, 4));
        check(bytes <= 64 + hunks.size() * 12);
        compressedMap(hunks, head, read(at + 16, bytes), size);
    }

    unsigned unpack(Hunk h, Bytes &out) {
        out.resize(size);
        if (h.codec == mini) {
            for (size_t j = 0; j < size; ++j)
                out[j] = static_cast<uint8_t>(h.offset >> (56 - 8 * (j % 8)));
            return frame;
        }
        if (h.codec == raw) {
            out = read(h.offset, size);
            return frame;
        }
        auto packed = read(h.offset, h.size);
        unsigned codec = codecs[h.codec];
        if (codec == 0x7a6c6962) { // zlib
            decode(packed, out, false);
            return frame;
        }
        if (codec != 0x63646c7a && codec != 0x63647a6c)
            throw std::runtime_error("Unsupported CHD data codec. Select a zlib or LZMA CD image.");
        // cdlz and cdzl split the main channel from subcode. ISO payloads
        // exclude the sync and ECC fields removed by the CD compressor.
        unsigned flags = (frames + 7) / 8, width = size < 65536 ? 2 : 3;
        auto bytes = be(packed, flags, width);
        unsigned start = flags + width;
        check(bytes && bytes <= packed.size() - start);
        out.resize(frames * mainBytes);
        decode(View(packed).subspan(start, static_cast<size_t>(bytes)), out, codec == 0x63646c7a);
        return mainBytes;
    }

  public:
    explicit Image(const std::filesystem::path &path) : length(std::filesystem::file_size(path)) {
        input.exceptions(std::ios::badbit | std::ios::failbit);
        input.open(path, std::ios::binary);
    }

    unsigned sector_count() const {
        return data.count;
    }

    bool prepare() {
        if (be(read(0, 8), 0, 8) != 0x4d436f6d70724844ULL)
            return false; // MComprHD
        auto head = read(0, 108);
        auto version = be(head, 12, 4);
        bool v4 = version == 4;
        check((v4 || version == 5) && be(head, 8, 4) == (v4 ? 108 : 124));
        size = static_cast<unsigned>(be(head, v4 ? 44 : 56, 4));
        auto logical = be(head, v4 ? 28 : 32, 8);
        // Bound untrusted expansion to a CD and a single decoder dictionary.
        check(size && size <= 1048576 && size % frame == 0);
        check(logical && logical % frame == 0 && logical / frame <= 100 * 60 * 75);
        frames = size / frame;
        data = track(be(head, v4 ? 36 : 48, 8), static_cast<unsigned>(logical / frame));
        map.resize(static_cast<size_t>((logical + size - 1) / size));
        if (v4) {
            check(be(head, 24, 4) == map.size() && be(head, 20, 4) <= 2 && !(head[19] & 1));
            codecs[0] = 0x7a6c6962;
            v4Map(map);
        } else {
            check(be(head, 60, 4) == frame);
            for (unsigned i = 0; i < 4; ++i)
                codecs[i] = static_cast<unsigned>(be(head, 16 + i * 4, 4));
            v5Map(map, be(head, 40, 8));
        }
        return true;
    }

    // Both preview and expansion decode only hunks intersecting the requested data.
    template <class Emit> void sectors(unsigned first, unsigned bytes, Emit emit) {
        check(uint64_t(first) * 2048 + bytes <= uint64_t(data.count) * 2048);
        Bytes buffer;
        unsigned pos = data.first + first;
        while (bytes) {
            unsigned stride = unpack(map[pos / frames], buffer);
            do {
                unsigned count = std::min(2048u, bytes);
                emit(reinterpret_cast<const char *>(buffer.data() + pos % frames * stride +
                                                    data.offset),
                     count);
                ++pos;
                bytes -= count;
            } while (bytes && pos % frames);
        }
    }

    bool expand(const std::filesystem::path &dest,
                const std::function<void(unsigned, unsigned)> &progress = {}) {
        if (!prepare())
            return false;
        std::ofstream iso;
        iso.exceptions(std::ios::badbit | std::ios::failbit);
        iso.open(dest, std::ios::binary);
        unsigned done = 0;
        sectors(0, data.count * 2048, [&](const char *block, unsigned count) {
            iso.write(block, static_cast<std::streamsize>(count));
            ++done;
            if (progress && (done % frames == 0 || done == data.count))
                progress(done, data.count);
        });
        iso.close();
        return true;
    }
};
} // namespace chd
