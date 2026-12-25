// SPDX-License-Identifier: GPL-3.0-or-later
// Little endian reading and writing of demo files.
#include "g_demo.h"
#include <algorithm>
#include <stdexcept>

namespace dfs::demo {
namespace {
constexpr unsigned kByteBits = 8;

/** Appends the low bytes of a value. */
template <class T> void put(std::string &out, T value) {
    for (size_t i = 0; i < sizeof(T); ++i) {
        out.push_back(static_cast<char>(static_cast<uint32_t>(value) >> (i * kByteBits)));
    }
}

/** Takes the next value from the bytes, which the caller has sized. */
template <class T> T take(std::string_view &in) {
    uint32_t value = 0;
    for (size_t i = 0; i < sizeof(T); ++i) {
        value |= uint32_t(static_cast<uint8_t>(in[i])) << (i * kByteBits);
    }
    in.remove_prefix(sizeof(T));
    return static_cast<T>(value);
}

/** Takes one record in the order the game reads it. */
Record take_record(std::string_view &in) {
    Record r;
    r.tickframes = take<uint8_t>(in);
    r.updateframes = take<uint8_t>(in);
    r.gameframe = take<uint32_t>(in);
    r.oldbuts = take<uint16_t>(in);
    r.buts = take<uint16_t>(in);
    r.newbuts = take<uint16_t>(in);
    r.relbuts = take<uint16_t>(in);
    for (auto &axis : r.axes) {
        axis = take<uint8_t>(in);
    }
    r.seed = take<uint32_t>(in);
    r.trailing = take<uint32_t>(in);
    return r;
}
} // namespace

uint32_t Demo::players() const {
    std::string_view word(reinterpret_cast<const char *>(header.data()), sizeof(uint32_t));
    return take<uint32_t>(word);
}

std::string serialize(const Demo &demo) {
    std::string out(demo.header.begin(), demo.header.end());
    out.reserve(kHeaderBytes + demo.records.size() * kRecordBytes);
    for (const auto &r : demo.records) {
        put(out, r.tickframes);
        put(out, r.updateframes);
        put(out, r.gameframe);
        put(out, r.oldbuts);
        put(out, r.buts);
        put(out, r.newbuts);
        put(out, r.relbuts);
        for (const auto axis : r.axes) {
            put(out, axis);
        }
        put(out, r.seed);
        put(out, r.trailing);
    }
    return out;
}

Demo parse(std::string_view bytes) {
    if (bytes.size() < kHeaderBytes || bytes.size() > kMaxFileBytes) {
        throw std::invalid_argument("A demo holds a 112 byte header and at most 4 MiB");
    }
    Demo demo;
    std::copy_n(bytes.begin(), kHeaderBytes, demo.header.begin());
    const uint32_t players = demo.players();
    if (players == 0 || players > kMaxPlayers) {
        throw std::invalid_argument("A demo header names 1 to 4 players");
    }
    bytes.remove_prefix(kHeaderBytes);
    if (bytes.size() % (kRecordBytes * players) != 0) {
        throw std::invalid_argument("A demo ends in the middle of a tick");
    }
    demo.records.reserve(bytes.size() / kRecordBytes);
    while (!bytes.empty()) {
        demo.records.push_back(take_record(bytes));
    }
    return demo;
}
} // namespace dfs::demo
