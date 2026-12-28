// SPDX-License-Identifier: GPL-3.0-or-later
// The light scene of a level, from made up level files and packs held in memory.
#include "fakes/fake_host.h"
#include "level/level_export.h"
#include "level/level_scene.h"
#include "level/p4ck.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {
using df::level::decode;
using df::level::encode;
using df::level::Scene;
using Bytes = std::vector<uint8_t>;
using Vec = std::array<float, 3>;

struct Strip {
    std::vector<Vec> corners;
    bool flip = false;
};
struct Chunk {
    int texture = 0;
    std::vector<Strip> strips;
};
struct Lamp {
    bool directional = false;
    Vec position{1, 2, 3};
    Vec direction{0, -1, 0};
    uint32_t colour = 0xff804000u;
    uint8_t intensity = 128;
};
struct Part {
    std::vector<Chunk> opaque, blended;
    std::vector<Lamp> lamps;
};
using Room = std::vector<Part>;

void put(Bytes &out, size_t at, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        out[at + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}
void put_float(Bytes &out, size_t at, float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    put(out, at, bits);
}
uint32_t grow(Bytes &out, size_t bytes) {
    const auto at = static_cast<uint32_t>(out.size());
    out.resize(out.size() + bytes);
    return at;
}

/** Writes the chunk list, packets and positions of one geometry set of a part. */
void put_set(Bytes &out, size_t part, size_t set, const std::vector<Chunk> &chunks) {
    if (chunks.empty()) {
        return;
    }
    size_t packets = 0, corners = 0;
    for (const auto &chunk : chunks) {
        packets += chunk.strips.size();
        for (const auto &strip : chunk.strips) {
            corners += strip.corners.size();
        }
    }
    const uint32_t list = grow(out, (chunks.size() + 1) * 24);
    const uint32_t heads = grow(out, packets * 16);
    const uint32_t positions = grow(out, corners * 12);
    put(out, part + 8 + set * 4, list);
    put(out, part + 20 + set * 24, heads);
    put(out, part + 24 + set * 24, positions);
    uint32_t packet = 0, corner = 0;
    size_t record = list;
    for (const auto &chunk : chunks) {
        put(out, record, static_cast<uint32_t>(chunk.texture));
        put(out, record + 4, packet);
        put(out, record + 8, static_cast<uint32_t>(chunk.strips.size()));
        put(out, record + 12, corner);
        const uint32_t first = corner;
        for (size_t s = 0; s < chunk.strips.size(); ++s) {
            const Strip &strip = chunk.strips[s];
            const uint32_t end = s + 1 == chunk.strips.size() ? 0x8000u : 0u;
            put(out, heads + packet++ * 16,
                static_cast<uint32_t>(strip.corners.size()) | end | (strip.flip ? 0x10000u : 0u));
            for (const auto &v : strip.corners) {
                for (size_t a = 0; a < 3; ++a) {
                    put_float(out, positions + corner * 12 + a * 4, v[a]);
                }
                ++corner;
            }
        }
        put(out, record + 16, corner - first);
        record += 24;
    }
    put(out, record + 20, UINT32_MAX);
}

/** A level file of these rooms with the texture numbers 70 and 71. */
Bytes level_file(const std::vector<Room> &rooms) {
    Bytes out(16);
    const uint32_t textures = grow(out, 3 * 16);
    put(out, textures, 70);
    put(out, textures + 16, 71);
    put(out, textures + 32, UINT32_MAX);
    const uint32_t table = grow(out, (rooms.size() + 2) * 44);
    put(out, 0, textures);
    put(out, 4, table);
    for (size_t r = 0; r < rooms.size(); ++r) {
        const uint32_t parts = grow(out, rooms[r].size() * 80);
        const uint32_t model = grow(out, 36);
        put(out, model, static_cast<uint32_t>(rooms[r].size()));
        put(out, table + (r + 1) * 44, model);
        for (size_t p = 0; p < rooms[r].size(); ++p) {
            const Part &part = rooms[r][p];
            const size_t at = parts + p * 80;
            put_set(out, at, 0, part.opaque);
            put_set(out, at, 1, part.blended);
            out[at + 6] = static_cast<uint8_t>(part.lamps.size());
            if (part.lamps.empty()) {
                continue;
            }
            const uint32_t lamps = grow(out, part.lamps.size() * 152);
            put(out, at + 16, lamps);
            for (size_t i = 0; i < part.lamps.size(); ++i) {
                const Lamp &lamp = part.lamps[i];
                const size_t l = lamps + i * 152;
                out[l + 6] = lamp.directional;
                for (size_t a = 0; a < 3; ++a) {
                    put_float(out, l + 68 + a * 4, lamp.position[a]);
                    put_float(out, l + 128 + a * 4, lamp.direction[a]);
                }
                put(out, l + 140, lamp.colour);
                out[l + 148] = lamp.intensity;
            }
        }
    }
    return out;
}

/** A floor of 4 by 2 units as one strip of two triangles. */
Strip floor_quad(float y = 0) {
    return {{{0, y, 0}, {0, y, 2}, {4, y, 0}, {4, y, 2}}};
}
Room plain_room(float y = 0) {
    return {{{{0, {floor_quad(y)}}}, {}, {Lamp{}}}};
}

bool refused(const Bytes &file) {
    try {
        (void)decode(file, {});
    } catch (const df::level::Refused &) {
        return true;
    }
    return false;
}

void surfaces_and_uv2_are_fixed() {
    const Scene scene = decode(level_file({plain_room()}), {});
    assert(scene.surfaces.size() == 1);
    const auto &s = scene.surfaces[0];
    assert(s.room == 1 && s.surface == 0 && s.material == 70);
    assert(s.flags == MOTECH_SURFACE_DEFAULT);
    assert((s.indices == std::vector<uint32_t>{0, 1, 2, 1, 3, 2}));
    // The floor is projected along y, so uv2 runs along z and then x.
    const float uv[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    for (size_t i = 0; i < 4; ++i) {
        assert(s.vertices[i].uv2[0] == uv[i][0] && s.vertices[i].uv2[1] == uv[i][1]);
        assert(s.vertices[i].normal.y == 1.0f);
    }
    const auto file = level_file({plain_room(), plain_room(3)});
    assert(encode(decode(file, {}), MOTECH_LIGHT_FILE_BINARY) ==
           encode(decode(file, {}), MOTECH_LIGHT_FILE_BINARY));
}

void surfaces_split_where_they_must() {
    // A flat strip that folds back over itself, a wall, a blended pane and a degenerate stitch.
    const Strip fold{{{0, 0, 0}, {0, 0, 2}, {4, 0, 0}, {1, 0, 1}}};
    const Strip wall{{{0, 0, 0}, {0, 2, 0}, {0, 0, 2}}, true};
    const Strip stitch{{{9, 0, 9}, {9, 0, 9}, {9, 0, 9}}};
    Part part{{{-1, {fold, stitch}}, {1, {wall}}}, {{0, {floor_quad(5)}}}, {}};
    const Scene scene = decode(level_file({{part}}), {});
    assert(scene.surfaces.size() == 4);
    assert(scene.surfaces[0].material == df::level::kNoMaterial);
    assert(scene.surfaces[0].indices.size() == 3 && scene.surfaces[1].indices.size() == 3);
    assert(scene.surfaces[2].material == 71);
    assert(scene.surfaces[2].vertices[0].normal.x != 0);
    assert(scene.surfaces[3].flags == MOTECH_SURFACE_RECEIVE_SHADOW);
    for (size_t i = 0; i < scene.surfaces.size(); ++i) {
        assert(scene.surfaces[i].surface == i);
    }
}

void a_light_scene_round_trips() {
    Room room = plain_room();
    room[0].lamps.push_back({true});
    const Scene scene = decode(level_file({room}), {});
    for (const auto format : {MOTECH_LIGHT_FILE_BINARY, MOTECH_LIGHT_FILE_JSON}) {
        const Bytes bytes = encode(scene, format);
        MoTechLightScene *read = nullptr;
        assert(motech_light_scene_read(bytes.data(), bytes.size(), format, &read) == MOTECH_OK);
        assert(read->surface_count == 1 && read->light_count == 2);
        const auto &s = read->surfaces[0];
        assert(s.room == 1 && s.material == 70 && s.vertex_count == 4 && s.index_count == 6);
        assert(std::memcmp(s.vertices, scene.surfaces[0].vertices.data(),
                           4 * sizeof(MoTechLightVertex)) == 0);
        const MoTechLight &point = read->lights[0].light, &spot = read->lights[1].light;
        assert(point.type == MOTECH_LIGHT_POINT && point.position.y == 2);
        assert(point.color.x == 1.0f && point.color.y == 128.0f / 255.0f && point.color.z > 0);
        assert(point.intensity == 0.5f && point.attenuation.range == 20.0f);
        assert(spot.type == MOTECH_LIGHT_SPOT && spot.direction.y == -1.0f);
        motech_light_scene_free(read);
    }
}

void live_rooms_stay_out_of_the_bake() {
    const Scene scene = decode(level_file({plain_room(), plain_room(3)}), {2});
    assert(scene.lights.size() == 2 && scene.lights[0].group == 0 && scene.lights[1].group == 2);
    const MoTechLightScene view{nullptr, scene.lights.data(), 0, 2};
    std::array<MoTechLight, 2> lights{};
    MoTechLightList list{lights.data(), 2, 0};
    assert(motech_light_scene_baked_lights(&view, &list) == MOTECH_OK && list.count == 1);
    assert(motech_light_scene_live_lights(&view, MOTECH_LIGHT_BACKEND_BAKED, &list) == MOTECH_OK);
    assert(list.count == 1);
    assert(motech_light_scene_group_lights(&view, 2, &list) == MOTECH_OK && list.count == 1);
}

void a_level_keeps_three_hundred_lights() {
    const Part part{{}, {}, std::vector<Lamp>(127)};
    const Scene scene = decode(level_file({{part, part, part}}), {});
    assert(scene.lights.size() == 300 && scene.dropped_lights == 81);
}

void corrupt_records_are_refused() {
    const Bytes good = level_file({plain_room()});
    assert(!refused(good));
    for (size_t keep : {size_t{2}, size_t{40}, good.size() - 1}) {
        assert(refused(Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(keep))));
    }
    Bytes bad = good;
    put(bad, 4, 0);
    assert(refused(bad));
    Room room = plain_room();
    room[0].opaque[0].texture = 2;
    assert(refused(level_file({room})));
    room = plain_room();
    room[0].opaque[0].strips[0].corners[1][0] = std::numeric_limits<float>::quiet_NaN();
    assert(refused(level_file({room})));
    room[0].opaque[0].strips[0].corners[1][0] = 1e9f;
    assert(refused(level_file({room})));
    room = plain_room();
    room[0].lamps[0] = {true, {0, 0, 0}, {0, 0, 0}};
    assert(refused(level_file({room})));
}

/** A gzip stream of one stored deflate block. */
Bytes gzip(const Bytes &data) {
    Bytes out{0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3, 1};
    const auto length = static_cast<uint16_t>(data.size());
    out.insert(out.end(), {static_cast<uint8_t>(length), static_cast<uint8_t>(length >> 8),
                           static_cast<uint8_t>(~length), static_cast<uint8_t>(~length >> 8)});
    out.insert(out.end(), data.begin(), data.end());
    const uint32_t trailer = grow(out, 8);
    put(out, trailer, df::p4ck::crc32(data));
    put(out, trailer + 4, static_cast<uint32_t>(data.size()));
    return out;
}

struct Stored {
    std::string name;
    Bytes data;
    uint32_t unpacked = 0; // Set for a compressed entry.
};

std::string pack(const std::vector<Stored> &files) {
    Bytes out{'P', '4', 'C', 'K', 0, 0, 0, 0, 0, 0, 0, 0};
    Bytes directory;
    for (const auto &file : files) {
        const uint32_t record = grow(directory, 60);
        std::memcpy(&directory[record], file.name.data(), file.name.size());
        put(directory, record + 48, static_cast<uint32_t>(out.size()));
        const auto stored = static_cast<uint32_t>(file.data.size());
        put(directory, record + 52, file.unpacked ? file.unpacked : stored);
        put(directory, record + 56, file.unpacked ? stored : 0);
        out.insert(out.end(), file.data.begin(), file.data.end());
    }
    put(out, 4, static_cast<uint32_t>(out.size()));
    put(out, 8, static_cast<uint32_t>(directory.size()));
    out.insert(out.end(), directory.begin(), directory.end());
    return {out.begin(), out.end()};
}

void the_levels_of_the_packs_are_written() {
    auto &disk = df::host::fake_disk();
    disk.clear();
    const Bytes level = level_file({plain_room()});
    Bytes damaged = gzip(level);
    damaged.back() ^= 1;
    const auto size = static_cast<uint32_t>(level.size());
    disk.put("/stage/PAK/asset-L1.PAK", pack({{"bg/level1/level1.raw", level},
                                              {"textures/x.qpm", {1}},
                                              {"bg/level2/level3.raw", {1}}}));
    disk.put("/stage/PAK/asset-L2.PAK", pack({{"bg/level5/level5.raw", gzip(level), size},
                                              {"bg/level6/level6.raw", damaged, size},
                                              {"bg/level7/level7.raw", {1, 2, 3}}}));
    disk.put("/stage/PAK/asset-MISC.PAK", "not a pack at all");
    disk.put("/stage/PAK/asset-TORN.PAK", pack({{"a", {1}}}) + "x");
    const auto report = df::level::export_lighting("/stage");
    assert(report.levels == 2 && report.refused.size() == 3);
    assert(report.refused[0].starts_with("level 6: Invalid compressed P4CK entry"));
    assert(report.refused[1].starts_with("level 7: "));
    assert(report.refused[2] == "asset-TORN.PAK: Invalid P4CK directory");
    const std::string binary = disk.text("/stage/levels/level1.light_scene.bin");
    assert(!binary.empty() && binary == disk.text("/stage/levels/level5.light_scene.bin"));
    assert(disk.text("/stage/levels/level1.light_scene.json").starts_with("{"));
    assert(!disk.has("/stage/levels/level6.light_scene.bin"));
}

} // namespace

int main() {
    surfaces_and_uv2_are_fixed();
    surfaces_split_where_they_must();
    a_light_scene_round_trips();
    live_rooms_stay_out_of_the_bake();
    a_level_keeps_three_hundred_lights();
    corrupt_records_are_refused();
    the_levels_of_the_packs_are_written();
}
