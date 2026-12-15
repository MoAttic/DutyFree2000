// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "df_recomp.h"
#include <algorithm>
#include <cassert>
#include <fstream>
#include <zlib.h>

namespace fixture {
using Bytes = std::vector<uint8_t>;

inline void put(Bytes &bytes, size_t pos, uint64_t value, unsigned width) {
    while (width) {
        bytes.at(pos + --width) = value & 255;
        value >>= 8;
    }
}

inline Bytes deflateRaw(const Bytes &data) {
    z_stream stream{};
    assert(deflateInit2(&stream, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK);
    Bytes out(deflateBound(&stream, data.size()));
    stream.next_in = const_cast<Bytef *>(data.data());
    stream.avail_in = data.size();
    stream.next_out = out.data();
    stream.avail_out = out.size();
    assert(deflate(&stream, Z_FINISH) == Z_STREAM_END);
    out.resize(stream.total_out);
    assert(deflateEnd(&stream) == Z_OK);
    return out;
}

inline Bytes lzmaRaw(const Bytes &data, const std::filesystem::path &dir) {
    // Independent test encoder only. No compression tools run during installation.
    std::ofstream(dir / "channel", std::ios::binary)
        .write(reinterpret_cast<const char *>(data.data()), data.size());
    auto result = df::run_process(
        {"xz", "--format=raw", "--lzma1=lc=3,lp=0,pb=2,dict=64KiB", "-c", "channel"}, dir);
    assert(result.exit_code == 0);
    return {result.stdout_data.begin(), result.stdout_data.end()};
}

inline unsigned crc16(const Bytes &bytes) {
    uint16_t crc = 0xffff;
    for (auto b : bytes) {
        crc ^= uint16_t(b) << 8;
        for (int i = 0; i < 8; ++i)
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

enum class Format { V4Raw, V4Zlib, V5Raw, Cdzl, Cdlz };

inline Bytes image(const Bytes &disc, Format format, const std::filesystem::path &work) {
    constexpr unsigned frames = 4, size = 2448 * frames, count = 6;
    bool v4 = format == Format::V4Raw || format == Format::V4Zlib;
    bool cd = format == Format::Cdzl || format == Format::Cdlz;
    unsigned header = v4 ? 108 : 124;
    unsigned meta = header + (cd ? 0 : count * (v4 ? 16 : 4));
    Bytes result(meta);
    auto record = [&](const std::string &text, bool last) {
        auto pos = result.size();
        result.resize(pos + 16);
        result.insert(result.end(), text.begin(), text.end());
        result.push_back(0);
        put(result, pos, v4 ? 0x43485452 : 0x43485432, 4);
        put(result, pos + 4, 0x01000000 + text.size() + 1, 4);
        if (!last)
            put(result, pos + 8, result.size(), 8);
    };
    // A short audio track occupies four padded frames. Its sentinel cdfl
    // packet cannot decode, so touching it would fail extraction.
    if (cd)
        record(
            "TRACK:1 TYPE:AUDIO SUBTYPE:NONE FRAMES:3 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0",
            false);
    record(std::string(cd ? "TRACK:2" : "TRACK:1") +
               (disc.at(15) == 2 ? " TYPE:MODE2_RAW" : " TYPE:MODE1_RAW") +
               " SUBTYPE:NONE FRAMES:22" +
               (v4 ? "" : " PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"),
           true);
    std::copy_n("MComprHD", 8, result.begin());
    put(result, 8, header, 4);
    put(result, 12, v4 ? 4 : 5, 4);
    put(result, v4 ? 28 : 32, (count + unsigned(cd)) * size, 8);
    put(result, v4 ? 36 : 48, meta, 8);
    put(result, v4 ? 44 : 56, size, 4);
    if (v4) {
        put(result, 20, format == Format::V4Zlib ? 1 : 0, 4);
        put(result, 24, count, 4);
    } else {
        put(result, 60, 2448, 4);
        if (cd) {
            put(result, 16, format == Format::Cdlz ? 0x63646c7a : 0x63647a6c, 4);
            put(result, 20, 0x6364666c, 4);
        } else {
            put(result, 40, header, 8);
            result.resize(size);
        }
    }

    auto first = result.size();
    Bytes rawMap;
    auto packet = [&](unsigned type, const Bytes &data, unsigned crc) {
        auto pos = rawMap.size();
        rawMap.resize(pos + 12);
        rawMap[pos] = type;
        put(rawMap, pos + 1, data.size(), 3);
        put(rawMap, pos + 4, result.size(), 6);
        put(rawMap, pos + 10, crc, 2);
        result.insert(result.end(), data.begin(), data.end());
    };
    if (cd)
        packet(1, {0xff}, 0);
    for (unsigned i = 0; i < count; ++i) {
        Bytes raw(size), channel(2352 * frames);
        for (unsigned j = 0; j < frames; ++j) {
            size_t at = (i * frames + j) * 2352;
            if (at + 2352 <= disc.size()) {
                std::copy_n(disc.begin() + at, 2352, raw.begin() + j * 2448);
                std::copy_n(disc.begin() + at, 2352, channel.begin() + j * 2352);
            }
        }
        if (cd) {
            auto data = format == Format::Cdlz ? lzmaRaw(channel, work) : deflateRaw(channel);
            Bytes packed(3);
            put(packed, 1, data.size(), 2);
            packed.insert(packed.end(), data.begin(), data.end());
            auto sub = deflateRaw(Bytes(96 * frames));
            packed.insert(packed.end(), sub.begin(), sub.end());
            packet(0, packed, crc16(raw));
        } else if (v4) {
            auto pos = header + i * 16;
            bool compressed = format == Format::V4Zlib;
            auto data = compressed ? deflateRaw(raw) : raw;
            put(result, pos, result.size(), 8);
            put(result, pos + 8, crc32(0, raw.data(), raw.size()), 4);
            put(result, pos + 12, data.size(), 2);
            result[pos + 15] = compressed ? 1 : 2;
            result.insert(result.end(), data.begin(), data.end());
        } else {
            put(result, header + i * 4, result.size() / size, 4);
            result.insert(result.end(), raw.begin(), raw.end());
        }
    }
    if (cd) {
        // Sixteen four-bit codes. Symbols 1,0,7,2 encode audio then six data hunks.
        Bytes bits{0x14, 0xd1, 0x07, 0x20};
        // The final nibble is padding. Write the lengths and CRCs MSB first.
        unsigned at = 28;
        auto emit = [&](uint8_t b) {
            bits[at / 8] |= b >> 4;
            bits.push_back(b << 4);
            at += 8;
        };
        for (size_t pos = 0; pos < rawMap.size(); pos += 12)
            for (auto k : {2, 3, 10, 11})
                emit(rawMap[pos + k]);
        auto map = result.size();
        put(result, 40, map, 8);
        result.resize(map + 16);
        put(result, map, bits.size(), 4);
        put(result, map + 4, first, 6);
        put(result, map + 10, crc16(rawMap), 2);
        result[map + 12] = 16;
        result.insert(result.end(), bits.begin(), bits.end());
    }
    return result;
}
} // namespace fixture
