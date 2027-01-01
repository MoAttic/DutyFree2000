// SPDX-License-Identifier: GPL-3.0-or-later
/** Made up object files, levels and animations in the layouts of the disc, for the glb tests. */
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dfs::test {
using Bytes = std::vector<uint8_t>;
using Vec = std::array<float, 3>;

inline void put(Bytes &out, size_t at, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        out[at + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}
inline uint32_t get(const Bytes &from, size_t at) {
    return uint32_t{from[at]} | uint32_t{from[at + 1]} << 8 | uint32_t{from[at + 2]} << 16 |
           uint32_t{from[at + 3]} << 24;
}
inline void put(Bytes &out, size_t at, const Vec &value) {
    for (size_t i = 0; i < 3; ++i) {
        put(out, at + 4 * i, std::bit_cast<uint32_t>(value[i]));
    }
}
inline float get_float(const Bytes &from, size_t at) {
    return std::bit_cast<float>(get(from, at));
}
/** Adds bytes at the next multiple of 16 and returns where they start. */
inline uint32_t grow(Bytes &out, size_t bytes) {
    const size_t at = (out.size() + 15) / 16 * 16;
    // GCC 14 warns of a write past the end when a vector of a known size grows in its own room.
    Bytes longer(at + bytes);
    std::copy(out.begin(), out.end(), longer.begin());
    out = std::move(longer);
    return static_cast<uint32_t>(at);
}

/** A chunk of strips. */
struct Chunk {
    uint32_t slot = 0;
    std::vector<std::vector<Vec>> strips;
};

/** Writes a geometry set. A skinned one has matrix numbers and normals. */
inline void put_set(Bytes &out, uint32_t part, uint32_t set, const std::vector<Chunk> &chunks,
                    bool skinned = false) {
    uint32_t packets = 0, vertices = 0;
    for (const Chunk &chunk : chunks) {
        packets += static_cast<uint32_t>(chunk.strips.size());
        for (const auto &strip : chunk.strips) {
            vertices += static_cast<uint32_t>(strip.size());
        }
        vertices = (vertices + 3) / 4 * 4;
    }
    const uint32_t list = grow(out, (chunks.size() + 1) * 24), heads = grow(out, packets * 16);
    const uint32_t places = grow(out, vertices * 12), coords = grow(out, vertices * 16);
    const uint32_t tints = grow(out, vertices * 4);
    const uint32_t binds = skinned ? grow(out, vertices * 4) : 0;
    const uint32_t normals = skinned ? grow(out, vertices * 12) : 0;
    put(out, part + 8 + set * 4, list);
    const std::array<uint32_t, 6> geometry{heads, places, coords, tints, binds, normals};
    for (size_t i = 0; i < geometry.size(); ++i) {
        put(out, part + 20 + set * 24 + i * 4, geometry[i]);
    }
    uint32_t packet = 0, vertex = 0, record = list;
    for (const Chunk &chunk : chunks) {
        const uint32_t first = vertex, first_packet = packet;
        for (const auto &strip : chunk.strips) {
            const bool last = &strip == &chunk.strips.back();
            put(out, heads + packet * 16,
                static_cast<uint32_t>(strip.size()) | (last ? 0x8000u : 0));
            put(out, heads + packet++ * 16 + 4, 0x1234u);
            for (const Vec &at : strip) {
                put(out, places + vertex * 12, at);
                put(out, coords + vertex * 16, {at[0] / 4, at[1] / 4, 1});
                put(out, tints + vertex * 4, 0x80402010u);
                if (skinned) {
                    put(out, binds + vertex * 4, vertex % 3);
                    put(out, normals + vertex * 12, {0, 0, 1});
                }
                ++vertex;
            }
        }
        const std::array<uint32_t, 6> fields{chunk.slot, first_packet,   packet - first_packet,
                                             first,      vertex - first, skinned ? 4u : 0u};
        for (size_t i = 0; i < fields.size(); ++i) {
            put(out, record + i * 4, fields[i]);
        }
        record += 24;
        vertex = (vertex + 3) / 4 * 4;
    }
    put(out, record + 20, ~0u);
}

/** The strips of a flat sheet of squares. */
inline std::vector<std::vector<Vec>> sheet(int columns, int rows, float z = 0) {
    std::vector<std::vector<Vec>> out;
    for (int y = 0; y < rows; ++y) {
        out.emplace_back();
        for (int x = 0; x <= columns; ++x) {
            out.back().push_back({float(x), float(y), z});
            out.back().push_back({float(x), float(y + 1), z});
        }
    }
    return out;
}

/** Adds the texture list with the textures 70 and 71. */
inline void put_textures(Bytes &out) {
    const uint32_t list = grow(out, 48);
    put(out, 0, list);
    put(out, list, 70);
    put(out, list + 16, 71);
    put(out, list + 32, ~0u);
}

/** The words of a model header after its parts, which the caller has filled. */
inline uint32_t put_parts(Bytes &out, const std::vector<Bytes> &parts) {
    const uint32_t start = grow(out, parts.size() * 80 + 44);
    for (size_t i = 0; i < parts.size(); ++i) {
        for (size_t b = 0; b < 80; ++b) {
            out[start + i * 80 + b] = parts[i][b];
        }
    }
    const auto header = static_cast<uint32_t>(start + parts.size() * 80);
    put(out, header, static_cast<uint32_t>(parts.size()));
    return header;
}

/** A part whose sets are written elsewhere in the file. */
inline Bytes part_of(Bytes &out, const std::vector<Chunk> &plain, const std::vector<Chunk> &blend,
                     bool skinned) {
    const uint32_t scratch = grow(out, 80);
    out[scratch] = skinned ? 1 : 0;
    out[scratch + 3] = out[scratch + 4] = 0xff;
    if (!plain.empty()) {
        put_set(out, scratch, 0, plain, skinned);
    }
    if (!blend.empty()) {
        put_set(out, scratch, 1, blend, skinned);
    }
    const auto from = out.begin() + scratch;
    return {from, from + 80};
}

/** An object file. Part 0 has two chunks, and part 1 a blended sheet that is skinned. */
inline Bytes object_file() {
    Bytes out(16);
    put(out, 8, 0xfeedu); // a word that nothing is known about
    put_textures(out);
    std::vector<Bytes> parts;
    parts.push_back(part_of(out, {{0, sheet(4, 4)}, {1, sheet(2, 1, 1)}}, {}, false));
    parts.push_back(part_of(out, {}, {{1, sheet(3, 2, 2)}}, true));
    put(out, 4, put_parts(out, parts));
    return out;
}

/** A level of one room with a sheet, a floor, a wall, a glass pane and a portal. */
inline Bytes level_file() {
    Bytes out(16);
    put_textures(out);
    const uint32_t model = put_parts(out, {part_of(out, {{0, sheet(2, 2)}}, {}, false)});
    const uint32_t floor = grow(out, 8 + 4 * 12), wall = grow(out, 36), glass = grow(out, 200);
    put(out, floor, 4);
    const std::array<Vec, 4> square{{{0, 0, 0}, {2, 0, 0}, {2, 0, 2}, {0, 0, 2}}};
    for (size_t i = 0; i < 4; ++i) {
        put(out, floor + 8 + i * 12, square[i]);
        put(out, glass + 16 + i * 40, square[i]);
        put(out, glass + 28 + i * 40, {square[i][0] / 2, square[i][2] / 2, 1});
    }
    put(out, glass + 4, 1);
    put(out, glass + 12, 4);
    put(out, wall + 4, {0, 0, 0});
    put(out, wall + 16, std::bit_cast<uint32_t>(3.0f));
    put(out, wall + 20, {2, 0, 0});
    put(out, wall + 32, std::bit_cast<uint32_t>(4.0f));
    const uint32_t portal = grow(out, 24 + 4 * 12);
    put(out, portal, 1);
    put(out, portal + 4, 2);
    put(out, portal + 8, {0, 1, 0});
    put(out, portal + 20, 4);
    for (size_t i = 0; i < 4; ++i) {
        put(out, portal + 24 + i * 12, square[i]);
    }
    const uint32_t lists = grow(out, 6 * 4), portals = grow(out, 3 * 4), rooms = grow(out, 3 * 44);
    put(out, lists, floor);
    put(out, lists + 8, wall);
    put(out, lists + 16, glass);
    put(out, portals + 4, portal);
    put(out, 4, rooms);
    put(out, 8, portals);
    put(out, rooms + 44, model);
    put(out, rooms + 52, lists);
    put(out, rooms + 56, lists + 8);
    put(out, rooms + 60, lists + 16);
    put(out, rooms + 64, {0, 0, 0});
    put(out, rooms + 76, {2, 4, 2});
    return out;
}

/** An animation with the keys 0, 4 and 10 and a track of each encoding. */
inline Bytes animation_file() {
    constexpr uint32_t kKeys = 3;
    Bytes out(48 + 16);
    put(out, 0, 11);
    put(out, 4, kKeys);
    put(out, 8, 4);
    put(out, 12, 77); // the tag of the right foot
    put(out, 28, 4);
    put(out, 52, 4);
    put(out, 56, 10);
    const uint32_t records = grow(out, size_t{4} * 32);
    for (uint32_t t = 0; t < 4; ++t) {
        const uint32_t type = std::array{0u, 2u, 4u, 8u}[t];
        put(out, records + t * 32, 100 + t);
        put(out, records + t * 32 + 4, type);
        put(out, records + t * 32 + 12, kKeys);
        const size_t step = (type == 4 || type == 8 ? 12 : 0) + (type == 2 || type == 8 ? 16 : 0);
        uint32_t at = grow(out, 28 + (kKeys - 1) * step);
        for (uint32_t key = 0; key < kKeys; ++key) {
            const auto turned = static_cast<float>(key) * 0.6f;
            if (key == 0 || type == 4 || type == 8) {
                put(out, at, {float(t), float(key), 0});
                at += 12;
            }
            if (key == 0 || type == 2 || type == 8) {
                put(out, at, {turned, 0, 0});
                put(out, at + 12, std::bit_cast<uint32_t>(key == 0 ? 1.0f : 1.0f - turned / 3));
                at += 16;
            }
        }
    }
    out.resize((out.size() + 15) / 16 * 16);
    return out;
}
} // namespace dfs::test
