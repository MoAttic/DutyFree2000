// SPDX-License-Identifier: GPL-3.0-or-later
// The light scene of a level, from made up level files and packs held in memory.
#include "cursor_fixture.h"
#include "fakes/fake_host.h"
#include "level/cloud_textures.h"
#include "level/level_export.h"
#include "level/level_light.h"
#include "level/level_scene.h"
#include "level/level_shade.h"
#include "level/level_texture.h"
#include "level/menu_textures.h"
#include "level/open_export.h"
#include "level/p4ck.h"
#include "level/png.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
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
    /** Added to every uv1, which is otherwise the x and z of the corner. */
    float shift = 0;
    /** The vertex color of each corner as the disc packs it, red first. */
    std::vector<uint32_t> colors{};
};
struct Chunk {
    int texture = 0;
    std::vector<Strip> strips;
    /** The format of the chunk, 2 being environment mapped. */
    uint32_t format = 0;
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
    const uint32_t coords = grow(out, corners * 16);
    const uint32_t colors = grow(out, corners * 4);
    put(out, part + 8 + set * 4, list);
    put(out, part + 20 + set * 24, heads);
    put(out, part + 24 + set * 24, positions);
    put(out, part + 28 + set * 24, coords);
    put(out, part + 32 + set * 24, colors);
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
            for (size_t c = 0; c < strip.corners.size(); ++c) {
                const Vec &v = strip.corners[c];
                put(out, colors + corner * 4,
                    c < strip.colors.size() ? strip.colors[c] : 0x80404040u);
                for (size_t a = 0; a < 3; ++a) {
                    put_float(out, positions + corner * 12 + a * 4, v[a]);
                }
                put_float(out, coords + corner * 16, v[0] + strip.shift);
                put_float(out, coords + corner * 16 + 4, v[2] + strip.shift);
                ++corner;
            }
        }
        put(out, record + 16, corner - first);
        put(out, record + 20, chunk.format);
        record += 24;
    }
    put(out, record + 20, UINT32_MAX);
}

/** A level file of these rooms with the texture numbers 70 and 71. 70 clamps s, 71 is nearest. */
Bytes level_file(const std::vector<Room> &rooms) {
    Bytes out;
    grow(out, 16);
    const uint32_t textures = grow(out, 3 * 16);
    put(out, textures, 70);
    put(out, textures + 4, 1);
    put(out, textures + 16, 71);
    put(out, textures + 28, 0x20000000u);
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

void uv1_comes_from_the_disc() {
    const Scene scene = decode(level_file({plain_room()}), {});
    for (const auto &v : scene.surfaces[0].vertices) {
        assert(v.uv1[0] == v.position.x && v.uv1[1] == v.position.z);
    }
    assert((scene.materials == std::map<uint32_t, uint32_t>{{70, df::level::kClampS}}));
    // Two strips on the same places with other uv1 are one place with two vertices each.
    Strip shifted = floor_quad();
    shifted.shift = 8;
    shifted.corners = {{4, 0, 0}, {4, 0, 2}, {8, 0, 0}, {8, 0, 2}};
    const Part part{{{1, {floor_quad(), shifted}}}, {}, {}};
    const Scene seam = decode(level_file({{part}}), {});
    assert(seam.surfaces.size() == 1 && seam.surfaces[0].vertices.size() == 8);
    assert((seam.materials == std::map<uint32_t, uint32_t>{{71, df::level::kNearest}}));
}

/** A chunk of format 2 is environment mapped. Its surface takes no texture of the level, so no
 *  normal of the disc is read as a texture coordinate, and it stays a surface of its own. */
void an_environment_mapped_chunk_takes_no_texture() {
    Strip beside = floor_quad();
    beside.corners = {{4, 0, 0}, {4, 0, 2}, {8, 0, 0}, {8, 0, 2}};
    const Part part{{{0, {floor_quad()}}, {1, {beside}, 2}}, {}, {}};
    const Scene scene = decode(level_file({{part}}), {});
    assert(scene.surfaces.size() == 2);
    assert(scene.surfaces[0].material == 70);
    assert(scene.surfaces[1].material == df::level::kReflectionMaterial);
    assert(scene.surfaces[1].flags == MOTECH_SURFACE_DEFAULT);
    assert((scene.materials == std::map<uint32_t, uint32_t>{{70, df::level::kClampS}}));
}

/** The alpha of a vertex color says how much a blended strip covers what lies under it, so it comes
 *  along, and corners of one place that cover differently stay two. */
void alpha_comes_from_the_disc() {
    Strip thinned = floor_quad();
    thinned.colors = {0x00404040u, 0x40404040u, 0x80404040u, 0x00404040u};
    const Part part{{{1, {floor_quad()}}}, {{1, {thinned}}}, {}};
    const Scene scene = decode(level_file({{part}}), {});
    assert(scene.surfaces.size() == 2);
    assert((scene.surfaces[0].alphas == std::vector<float>(4, 1.0f)));
    std::vector<float> alphas = scene.surfaces[1].alphas;
    std::ranges::sort(alphas);
    assert((alphas == std::vector<float>{0, 0, 0.5f, 1}));

    // A neighbour that shares an edge but covers nothing keeps its own corners on that edge.
    Strip beside = floor_quad();
    beside.corners = {{4, 0, 0}, {4, 0, 2}, {8, 0, 0}, {8, 0, 2}};
    beside.colors = std::vector<uint32_t>(4, 0x00404040u);
    const Part joined{{{1, {floor_quad(), beside}}}, {}, {}};
    const Scene seam = decode(level_file({{joined}}), {});
    assert(seam.surfaces.size() == 1 && seam.surfaces[0].vertices.size() == 8);
}

/** The disc holds PS2 floats past the range of a host float, which keep their level. */
void uv1_past_the_host_range_reads_as_zero() {
    constexpr float kHostInfinity = std::numeric_limits<float>::infinity();
    constexpr float kHostNan = std::numeric_limits<float>::quiet_NaN();
    for (const float beyond : {kHostInfinity, -kHostInfinity, kHostNan}) {
        Room room = plain_room();
        room[0].opaque[0].strips[0].shift = beyond;
        const Scene scene = decode(level_file({room}), {});
        assert(scene.surfaces.size() == 1 && scene.surfaces[0].vertices.size() == 4);
        for (const auto &v : scene.surfaces[0].vertices) {
            assert(v.uv1[0] == 0.0f && v.uv1[1] == 0.0f);
        }
    }
}

/** A 3 by 2 indexed texture whose color i is (i, i + 1, i + 2) with the alpha of the GS. */
Bytes indexed_texture(uint8_t alpha) {
    const std::string head = "Q8\n3 2\n255 v 256\n";
    Bytes out(head.begin(), head.end());
    for (int i = 0; i < 256; ++i) {
        out.insert(out.end(), {static_cast<uint8_t>(i), static_cast<uint8_t>(i + 1),
                               static_cast<uint8_t>(i + 2), alpha});
    }
    out.insert(out.end(), {0, 10, 20, 30, 40, 50});
    return out;
}

void textures_decode_to_rgba() {
    const auto texture = df::level::decode_albedo(indexed_texture(128));
    assert(texture.width == 4 && texture.height == 2 && texture.rgba.size() == 32);
    const Bytes first_row{0, 1, 2, 255, 10, 11, 12, 255, 20, 21, 22, 255, 20, 21, 22, 255};
    assert(std::equal(first_row.begin(), first_row.end(), texture.rgba.begin()));
    assert(texture.rgba[16] == 30 && texture.rgba[28] == 50);
    assert(df::level::decode_albedo(indexed_texture(64)).rgba[3] == 128);
    assert(df::level::decode_albedo(indexed_texture(255)).rgba[3] == 255);
    const std::string head = "Q6\n1 1\n255\n";
    Bytes direct(head.begin(), head.end());
    direct.insert(direct.end(), {9, 8, 7, 0});
    assert((df::level::decode_albedo(direct).rgba == Bytes{9, 8, 7, 0}));
    direct.pop_back();
    try {
        (void)df::level::decode_albedo(direct);
        assert(false);
    } catch (const std::runtime_error &) {
    }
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
        assert(point.intensity >= 0.0f && point.attenuation.range == 20.0f);
        assert(spot.type == MOTECH_LIGHT_SPOT && spot.direction.y == -1.0f);
        motech_light_scene_free(read);
    }
}

/** The vertex colors of a floor under a white lamp of one intensity. */
std::vector<uint32_t> lit_colors(const Scene &flat, const Lamp &lamp, float base, float intensity) {
    std::vector<uint32_t> colors;
    for (const auto &v : flat.surfaces[0].vertices) {
        const float x = lamp.position[0] - v.position.x, y = lamp.position[1] - v.position.y,
                    z = lamp.position[2] - v.position.z;
        const float distance = std::sqrt(x * x + y * y + z * z), share = distance / 20.0f;
        const float window = 1.0f - share * share * share * share;
        const float lit = base + intensity * window * window * y / distance;
        const auto byte = static_cast<uint32_t>(std::lround(lit * 128.0f));
        colors.push_back(byte | byte << 8 | byte << 16);
    }
    return colors;
}

/** A lamp gets its brightness from the vertex colors. */
void light_comes_from_the_vertex_colors() {
    // Two of the four corners lie far from the lamp and so hold close to the base alone.
    const Strip floor{{{0, 0, 0}, {0, 0, 2}, {14, 0, 0}, {14, 0, 2}}};
    const Lamp lamp{false, {0, 1, 1}, {0, -1, 0}, 0xffffff00u, 0};
    Room room{{{{0, {floor}}}, {}, {lamp}}};
    const Scene flat = decode(level_file({room}), {});
    room[0].opaque[0].strips[0].colors = lit_colors(flat, lamp, 0.25f, 1.0f);
    const Scene scene = decode(level_file({room}), {});
    assert(scene.lights[0].light.intensity > 0.8f && scene.lights[0].light.intensity < 1.2f);
}

/** Adds a parallelogram that faces along u cross v. */
void add_quad(Scene &scene, MoTechVec3 at, MoTechVec3 u, MoTechVec3 v) {
    df::level::Surface surface;
    surface.room = 1;
    surface.surface = static_cast<uint32_t>(scene.surfaces.size());
    surface.flags = MOTECH_SURFACE_DEFAULT;
    MoTechVec3 n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const float length = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    n = {n.x / length, n.y / length, n.z / length};
    for (const auto &[a, b] : {std::pair{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}}) {
        surface.vertices.push_back(
            {{at.x + u.x * a + v.x * b, at.y + u.y * a + v.y * b, at.z + u.z * a + v.z * b},
             n,
             {a, b},
             {a, b}});
        surface.colors.push_back({0.5f, 0.5f, 0.5f});
    }
    surface.indices = {0, 1, 2, 0, 2, 3};
    scene.surfaces.push_back(std::move(surface));
}

/** A paved yard with two walls that cross in the middle, open to the sky. Its faces look up and to
 * all four sides, so only one sun explains their light. */
Scene yard() {
    Scene scene;
    for (int x = 0; x < 8; ++x) {
        for (int z = 0; z < 8; ++z) {
            add_quad(scene, {static_cast<float>(x), 0, static_cast<float>(z)}, {0, 0, 1},
                     {1, 0, 0});
        }
    }
    for (int i = 0; i < 8; ++i) {
        const auto at = static_cast<float>(i);
        add_quad(scene, {4, 0, at}, {0, 0, 1}, {0, 2, 0});
        add_quad(scene, {4, 0, at}, {0, 2, 0}, {0, 0, 1});
        add_quad(scene, {at, 0, 4}, {1, 0, 0}, {0, 2, 0});
        add_quad(scene, {at, 0, 4}, {0, 2, 0}, {1, 0, 0});
    }
    return scene;
}

/** Lights the vertex colors of a scene the way Authentic was lit, with a sun and its shadows. */
void paint(Scene &scene, const MoTechLight &sun) {
    const df::level::Shade shade(df::level::surfaces_of(scene));
    for (auto &surface : scene.surfaces) {
        for (size_t v = 0; v < surface.vertices.size(); ++v) {
            const MoTechLightVertex &at = surface.vertices[v];
            const float facing = -(at.normal.x * sun.direction.x + at.normal.y * sun.direction.y +
                                   at.normal.z * sun.direction.z);
            const MoTechVec3 from =
                df::level::inside_corner(at.position, surface.vertices[(v + 2) % 4].position);
            const float lit = std::max(facing, 0.0f) * shade.sun_share(sun, from, at.normal);
            surface.colors[v] = {0.5f + sun.color.x * lit, 0.5f + sun.color.y * lit,
                                 0.5f + sun.color.z * lit};
        }
    }
}

/** The sun of an outdoor level comes back from the vertex colors with its direction and color. */
void a_sun_comes_from_the_vertex_colors() {
    MoTechLight sun{};
    sun.type = MOTECH_LIGHT_DIRECTIONAL;
    sun.direction = {0.6f, -0.8f, 0};
    sun.color = {1.0f, 0.75f, 0.5f};
    sun.intensity = 1;
    Scene scene = yard();
    paint(scene, sun);
    df::level::derive_light(scene);
    assert(scene.lights.size() == 1 && scene.lights[0].group == 0);
    const MoTechLight &found = scene.lights[0].light;
    assert(found.type == MOTECH_LIGHT_DIRECTIONAL && motech_light_valid(&found));
    assert(found.direction.x * 0.6f - found.direction.y * 0.8f > 0.97f);
    assert(std::fabs(found.intensity - 1.0f) < 0.2f);
    assert(found.color.x == 1.0f && std::fabs(found.color.z - 0.5f) < 0.05f);

    // Dusk painted over a third of the paving leaves the sun as bright as the clean paving shows
    // it.
    Scene dusky = yard();
    paint(dusky, sun);
    for (size_t s = 0; s < 64; s += 3) {
        for (MoTechVec3 &color : dusky.surfaces[s].colors) {
            color = {0.5f + (color.x - 0.5f) * 0.4f, 0.5f + (color.y - 0.5f) * 0.4f,
                     0.5f + (color.z - 0.5f) * 0.4f};
        }
    }
    df::level::derive_light(dusky);
    assert(dusky.lights.size() == 1 && dusky.lights[0].light.intensity > 0.9f);

    // The same colors under a roof show no sun, and neither do even colors in the open.
    Scene roofed = yard();
    paint(roofed, sun);
    add_quad(roofed, {-50, 6, -50}, {100, 0, 0}, {0, 0, 100});
    df::level::derive_light(roofed);
    assert(roofed.lights.empty());
    Scene even = yard();
    df::level::derive_light(even);
    assert(even.lights.empty());
}

/** Every vertex keeps the byte of each channel, from black over a night wall to the brightest. */
void a_painted_light_file_round_trips() {
    const std::vector<df::level::Painted> colors{{{0, 0.25f, 0.5f}, 0},
                                                 {{1, 1.0f / 128.0f, 255.0f / 128.0f}, 1}};
    const Bytes bytes = df::level::encode_painted_light(colors);
    assert((Bytes{bytes.end() - 8, bytes.end()} == Bytes{0, 32, 64, 0, 128, 1, 255, 128}));
    const auto read = df::level::read_painted_light(bytes);
    assert(read.size() == 2);
    for (size_t i = 0; i < read.size(); ++i) {
        const MoTechVec3 &got = read[i].color, &want = colors[i].color;
        assert(got.x == want.x && got.y == want.y && got.z == want.z);
        assert(read[i].alpha == colors[i].alpha);
    }
    const auto refused_file = [](const Bytes &file) {
        try {
            (void)df::level::read_painted_light(file);
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    };
    Bytes bad = bytes;
    bad.pop_back();
    assert(refused_file(bad));
    bad = bytes;
    bad[4] = 1; // a file of the version without alpha
    assert(refused_file(bad));
    bad = bytes;
    bad.push_back(0);
    assert(refused_file(bad));
    bad = bytes;
    bad[0] = 'X';
    assert(refused_file(bad));
    bad = bytes;
    bad[4] = 3; // another version
    assert(refused_file(bad));
    assert(refused_file(Bytes{bytes.begin(), bytes.begin() + 9}));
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

/** Puts the open file of a level with this number on the fake stage. */
void put_level(uint32_t number, const Bytes &level) {
    const std::string name = "level" + std::to_string(number);
    const auto place = df::level::open_place("bg/" + name + "/" + name + ".raw");
    const Bytes open = place.kind->open(level).bytes;
    df::host::fake_disk().put("/stage/" + place.path, {open.begin(), open.end()});
}

/** Puts the list of the open files on the fake stage, with the levels of these numbers and the open
 *  texture 70. */
void put_level_list(const std::vector<uint32_t> &numbers) {
    std::string files =
        R"({"disc": "bg/level2/level3.raw", "file": "levels/none.glb", "note": ""})";
    for (const uint32_t number : numbers) {
        const std::string name = "level" + std::to_string(number);
        files += R"(, {"disc": "bg/)" + name + "/" + name + R"(.raw", "file": "levels/)" + name +
                 "/" + name + R"(.glb", "note": "level"})";
    }
    const auto place = df::level::open_place("textures/0070.qpm");
    const auto open = place.kind->open(indexed_texture(128));
    auto &disk = df::host::fake_disk();
    disk.put("/stage/" + place.path, {open.bytes.begin(), open.bytes.end()});
    disk.put("/stage/defs/disc.json",
             R"({"schema": 4, "packs": {"BG.PAK": [)" + files +
                 R"(], "MISC.PAK": [{"disc": "Textures/0070.qpm", "file": ")" + place.path +
                 R"(", "note": ")" + open.note + R"("}]}})");
}

void the_levels_of_the_open_files_are_written() {
    auto &disk = df::host::fake_disk();
    disk.clear();
    Room other = plain_room();
    other[0].opaque[0].texture = 1;
    put_level_list({1, 5, 6, 7, 8});
    put_level(1, level_file({plain_room()}));
    put_level(5, level_file({plain_room()}));
    disk.put("/stage/levels/level6/level6.glb", "no glb file");
    put_level(8, level_file({other}));
    // An older release left its copy of the pack, which nothing reads any more.
    disk.put("/stage/PAK/asset-BG.PAK",
             pack({{"bg/level9/level9.raw", level_file({plain_room()})}}));
    // A level finds its textures in any pack, and an open one wins over that of another pack.
    const Bytes picture = indexed_texture(128);
    Bytes damaged = gzip(picture);
    damaged.back() ^= 1;
    const auto size = static_cast<uint32_t>(picture.size());
    disk.put("/stage/PAK/asset-MISC.PAK", "not a pack at all");
    disk.put("/stage/PAK/asset-TEX.PAK", pack({{"textures/x.qpm", {1}},
                                               {"textures/0070.qpm", damaged, size},
                                               {"textures/0071.qpm", damaged, size}}));
    disk.put("/stage/PAK/asset-TORN.PAK", pack({{"a", {1}}}) + "x");
    // What an earlier export and a bake left is gone afterwards. The open files of a level stay.
    const std::vector<std::string> stale{"level1.light_bake.bin", "level1.older.bin",
                                         "level6.light_scene.json", "level40.albedo.bin"};
    for (const std::string &name : stale) {
        disk.put("/stage/levels/" + name, "old");
    }
    disk.put("/stage/levels/level.json", "open");
    disk.put("/stage/levels/lighting_version.txt", "3\n");
    assert(!df::level::lighting_is_current("/stage"));
    const auto report = df::level::export_lighting("/stage");
    assert(df::level::lighting_is_current("/stage"));
    for (const std::string &name : stale) {
        assert(!disk.has("/stage/levels/" + name));
    }
    assert(disk.has("/stage/levels/level1/level1.glb") && disk.has("/stage/levels/level.json"));
    assert(report.levels == 2 && report.refused.size() == 4);
    assert(report.refused[0] == "asset-TORN.PAK: Invalid P4CK directory");
    assert(report.refused[1].starts_with("level 6: levels/level6/level6.glb: "));
    assert(report.refused[2] == "level 7: The pack has no levels/level7/level7.glb");
    assert(report.refused[3] == "level 8: texture 71: Invalid compressed P4CK entry");
    const std::string binary = disk.text("/stage/levels/level1.light_scene.bin");
    assert(!binary.empty() && binary == disk.text("/stage/levels/level5.light_scene.bin"));
    assert(disk.text("/stage/levels/level1.light_scene.json").starts_with("{"));
    const std::string albedo = disk.text("/stage/levels/level1.albedo.bin");
    const std::string painted = disk.text("/stage/levels/level1.painted_light.bin");
    const auto texture = df::level::decode_albedo(indexed_texture(128));
    // Magic, version, count, then material, flags, width and height before the texels.
    assert(albedo.size() == 12 + 16 + texture.rgba.size() && albedo.starts_with("DFAL"));
    assert(albedo[4] == 1 && albedo[8] == 1 && albedo[12] == 70 && albedo[16] == 1);
    assert(albedo[20] == 4 && albedo[24] == 2);
    // The renderer reads back what was written, and nothing that is cut, long or another file.
    const std::vector<uint8_t> bytes(albedo.begin(), albedo.end());
    const auto read = df::level::read_albedo(bytes);
    assert(read.size() == 1 && read[0].material == 70 && read[0].flags == 1);
    assert(read[0].width == 4 && read[0].height == 2 && read[0].rgba == texture.rgba);
    const auto refused = [](std::vector<uint8_t> file) {
        try {
            (void)df::level::read_albedo(file);
        } catch (const std::runtime_error &) {
            return true;
        }
        return false;
    };
    std::vector<uint8_t> bad = bytes;
    bad.pop_back();
    assert(refused(bad));
    bad = bytes;
    bad.push_back(0);
    assert(refused(bad));
    bad = bytes;
    bad[0] = 'X';
    assert(refused(bad));
    bad = bytes;
    bad[20] = 3; // a width that is no power of two
    assert(refused(bad));
    // One color for each of the four corners of the floor.
    assert(df::level::read_painted_light(Bytes{painted.begin(), painted.end()}).size() == 4);
    assert(!disk.has("/stage/levels/level6.light_scene.bin"));
    assert(!disk.has("/stage/levels/level8.light_scene.bin"));
    assert(!disk.has("/stage/levels/level9.light_scene.bin"));

    disk.files.erase("/stage/PAK/asset-TEX.PAK");
    put_level_list({8});
    assert(df::level::export_lighting("/stage").refused.back() ==
           "level 8: texture 71: it is in no pack");
    disk.files.erase("/stage/defs/disc.json");
    assert(df::level::export_lighting("/stage").refused.back() ==
           "MISC.PAK: The pack has no defs/disc.json");
}

/** A white 16 by 16 indexed texture whose color i has alpha i. */
Bytes cloud_texture(uint8_t first) {
    const std::string head = "Q8\n16 16\n255 v 256\n";
    Bytes out(head.begin(), head.end());
    for (int i = 0; i < 256; ++i) {
        out.insert(out.end(), {255, 255, 255, static_cast<uint8_t>(i)});
    }
    out.insert(out.end(), size_t{16} * 16, first);
    return out;
}

/** The two wallpaper layers come from the front end pack, in the order the console draws them,
 *  with their alpha as the console holds it. */
void the_clouds_are_read_from_their_pack() {
    const std::string held = pack({{"textures/misc/back1.qpm", cloud_texture(193)},
                                   {"textures/misc/clouds.qpm", cloud_texture(170)}});
    const auto read_of = [](const std::string &bytes) {
        return df::p4ck::Reader([&bytes](size_t offset, size_t size) {
            return std::vector<uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                                        bytes.begin() + static_cast<std::ptrdiff_t>(offset + size));
        });
    };
    const auto layers =
        df::level::read_clouds(df::level::pack_textures(read_of(held), held.size()));
    assert(layers[0].width == 16 && layers[0].texels[0] == 0xAAFFFFFFu);
    assert(layers[1].texels[100] == 0xC1FFFFFFu);
    const std::string short_of = pack({{"textures/misc/clouds.qpm", cloud_texture(1)}});
    const std::string odd = pack({{"textures/misc/clouds.qpm", indexed_texture(128)},
                                  {"textures/misc/back1.qpm", cloud_texture(1)}});
    try {
        (void)df::level::read_clouds(df::level::pack_textures(read_of(odd), odd.size()));
        assert(false);
    } catch (const std::runtime_error &) {
    }
    try {
        (void)df::level::read_clouds(df::level::pack_textures(read_of(short_of), short_of.size()));
        assert(false);
    } catch (const std::runtime_error &) {
    }
}

/** A texture of 32 by 16 texels with full color, solid in a rectangle and clear around it. */
Bytes box_texture(int left, int top, int right, int bottom) {
    const std::string head = "Q6\n32 16\n255\n";
    Bytes out(head.begin(), head.end());
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 32; ++x) {
            const bool solid = x >= left && x < right && y >= top && y < bottom;
            out.insert(out.end(), {255, 255, 255, static_cast<uint8_t>(solid ? 128 : 0)});
        }
    }
    return out;
}

/** Puts a number into a program, lowest byte first. */
void poke(Bytes &program, size_t at, uint32_t value, size_t bytes = 4) {
    for (size_t i = 0; i < bytes; ++i) {
        program[at + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

/** The letters of the menus come from the tables of the program and the textures of the pack, as a
 *  field of distances whose edge lies where the letter ends. */
void the_menu_letters_are_read_from_the_disc() {
    // Three fonts share one letter table, one spacing table and one kerning table.
    constexpr uint32_t base = 0x1000, letters = 0x100, spacing = 0x600, kerning = 0xC00;
    Bytes program(0x1000);
    for (uint32_t face = 0; face < 3; ++face) {
        poke(program, face * 24, base + letters);
        poke(program, face * 24 + 4, base + spacing);
        poke(program, face * 24 + 8, base + kerning);
    }
    for (uint32_t at = 0; at < 95; ++at) {
        const uint32_t to = letters + at * 10;
        poke(program, to, 2, 2);
        poke(program, to + 2, 1, 2);
        // The last column and row. The space and the letter looked at are 10 by 8 texels, and the
        // others one, so that the test stays short.
        poke(program, to + 4, at < 2 ? 11 : 2, 2);
        poke(program, to + 6, at < 2 ? 8 : 1, 2);
        poke(program, to + 8, 3, 1);
        poke(program, spacing + at * 12, at % 11);
        poke(program, spacing + at * 12 + 4, at % 7);
        poke(program, spacing + at * 12 + 8, static_cast<uint32_t>(-2));
    }
    poke(program, kerning + 4, static_cast<uint32_t>(-4));
    const auto tables = df::level::read_letter_tables(
        [&](uint32_t address, uint32_t size) {
            return std::span<const uint8_t>(program).subspan(address - base, size);
        },
        base);
    assert(tables[2].kerning[1] == -4 && tables[1].letters[12].column == 1);
    assert(tables[1].letters[12].row == 5 && tables[0].letters[5].bearing == -2);
    const std::map<std::string, Bytes, std::less<>> files = {
        {"textures/misc/font09.qpm", box_texture(4, 3, 10, 7)},
        {"textures/misc/font07.qpm", box_texture(4, 3, 10, 7)},
        {"textures/misc/newsfont.qpm", box_texture(4, 3, 10, 7)},
        {"textures/misc/mm_cursor21.qpm", box_texture(8, 4, 24, 12)},
        {"textures/misc/mm_cursor22.qpm", box_texture(8, 4, 24, 12)},
        {"textures/misc/mm_edge.qpm", box_texture(0, 0, 32, 16)}};
    const auto read = [&files](std::string_view name) { return files.find(name)->second; };
    const auto art = df::level::read_menu_art(read, tables);
    assert(art.frame.width == 32 && art.frame.texels[0] == 0xffffffffu && art.spread == 4.0f);
    assert(art.fonts[2].letters[0].width == 10 && art.fonts[2].letters[0].shape.source.w == 0);
    const auto &shape = art.fonts[2].letters[1].shape;
    // Two texels a unit, two clear units around the letter, and three lines down.
    assert(shape.source.w == 28 && shape.place.w == 14 && shape.place.x == -2);
    assert(std::abs(shape.place.y - (3 * dfs::sys::kMenuLine - 2)) < 0.001f);
    assert(std::abs(shape.source.h - 2 * shape.place.h) < 0.001f);
    const auto level = [&](float x, float y) {
        // A place in units from the top left of the letter, whose solid part is 2..8 by 2..6.
        const auto column = static_cast<size_t>(shape.source.x + (x + 2) * 2);
        const auto line = static_cast<size_t>(shape.source.y + (y * dfs::sys::kMenuLine + 2) * 2);
        return art.field.texels[line * static_cast<size_t>(art.field.width) + column] >> 24;
    };
    assert(level(5, 4) == 255 && level(-1.5f, 4) == 0 && level(5, -0.5f) == 0);
    assert(level(1.75f, 4) < 128 && level(1.75f, 4) > 64 && level(2.25f, 4) > 127);
    // An arrow has two rows for each line.
    assert(art.left_arrow.place.w == 36);
    assert(std::abs(art.left_arrow.place.h - (8 * dfs::sys::kMenuLine + 4)) <= 0.5f);
    // A letter outside its texture is a broken disc.
    auto broken = tables;
    broken[1].letters[9].x = 32;
    bool refused = false;
    try {
        (void)df::level::read_menu_art(read, broken);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    assert(refused);
}

/** Appends a chunk of a PNG file. */
void add_chunk(Bytes &out, std::string_view type, const Bytes &data) {
    const auto word = [&out](uint32_t value) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>(value >> shift));
        }
    };
    word(static_cast<uint32_t>(data.size()));
    Bytes typed(type.begin(), type.end());
    typed.insert(typed.end(), data.begin(), data.end());
    out.insert(out.end(), typed.begin(), typed.end());
    word(df::p4ck::crc32(typed));
}

/** A PNG file of filtered lines in one stored block. */
Bytes png_file(uint8_t width, uint8_t height, const Bytes &lines, uint8_t color = 6) {
    Bytes out = {137, 80, 78, 71, 13, 10, 26, 10};
    add_chunk(out, "IHDR", {0, 0, 0, width, 0, 0, 0, height, 8, color, 0, 0, 0});
    const auto size = static_cast<uint16_t>(lines.size());
    Bytes packed = {0x78, 1, 1};
    for (const uint16_t half : {size, static_cast<uint16_t>(~size)}) {
        packed.insert(packed.end(), {static_cast<uint8_t>(half), static_cast<uint8_t>(half >> 8)});
    }
    packed.insert(packed.end(), lines.begin(), lines.end());
    packed.insert(packed.end(), 4, 0);
    add_chunk(out, "IDAT", packed);
    add_chunk(out, "IEND", {});
    return out;
}

/** A cursor picture is a PNG file with any filter, and nothing else is taken. */
void cursor_pictures_are_decoded() {
    const Bytes lines = {1, 10, 20, 30, 40, 1, 1, 1, 1,  // left
                         2, 1,  1,  1,  1,  1, 1, 1, 1,  // up
                         3, 0,  0,  0,  0,  0, 0, 0, 0,  // average
                         4, 1,  1,  1,  1,  1, 1, 1, 1}; // Paeth
    const auto picture = df::png::decode(png_file(2, 4, lines));
    assert(picture.width == 2 && picture.height == 4);
    assert(picture.rgba[4] == 11 && picture.rgba[8] == 11 && picture.rgba[12] == 12);
    assert(picture.rgba[16] == 5 && picture.rgba[20] == 8);
    assert(picture.rgba[24] == 6 && picture.rgba[28] == 9);
    Bytes torn = png_file(2, 4, lines);
    torn[40] ^= 1;
    for (const Bytes &bad : {torn, png_file(2, 4, lines, 2), png_file(2, 5, lines), Bytes{1, 2}}) {
        bool refused = false;
        try {
            (void)df::png::decode(bad);
        } catch (const std::runtime_error &) {
            refused = true;
        }
        assert(refused);
    }
    // A sheet holds both pictures in three sizes, and a clear texel gives no color to its size.
    Bytes half;
    for (int y = 0; y < 128; ++y) {
        half.push_back(0);
        for (int x = 0; x < 128; ++x) {
            const bool solid = x % 2 == 0;
            half.insert(half.end(), {static_cast<uint8_t>(solid ? 200 : 0), 0, 0,
                                     static_cast<uint8_t>(solid ? 255 : 0)});
        }
    }
    // One stored block holds fewer bytes than the picture, so the file has two.
    const auto file = [&] {
        Bytes out = {137, 80, 78, 71, 13, 10, 26, 10};
        add_chunk(out, "IHDR", {0, 0, 0, 128, 0, 0, 0, 128, 8, 6, 0, 0, 0});
        Bytes packed = {0x78, 1};
        for (size_t at = 0; at < half.size();) {
            const size_t size = std::min<size_t>(half.size() - at, 65535);
            packed.push_back(at + size == half.size() ? 1 : 0);
            for (const size_t word : {size, ~size}) {
                packed.insert(packed.end(),
                              {static_cast<uint8_t>(word), static_cast<uint8_t>(word >> 8)});
            }
            packed.insert(packed.end(), half.begin() + static_cast<std::ptrdiff_t>(at),
                          half.begin() + static_cast<std::ptrdiff_t>(at + size));
            at += size;
        }
        packed.insert(packed.end(), 4, 0);
        add_chunk(out, "IDAT", packed);
        add_chunk(out, "IEND", {});
        return out;
    }();
    const auto sheet = df::level::cursor_sheet(file, file);
    assert(sheet.width == 256 && sheet.height == 224);
    assert(sheet.texels[0] == 0xff0000c8u && sheet.texels[129] == 0);
    assert(sheet.texels[size_t{128} * 256] == 0x7f0000c8u);
}

/** The setup writes the open cursor files that a pack lacks and leaves the others alone. */
void the_cursors_of_the_packs_are_written() {
    auto &disk = df::host::fake_disk();
    disk.clear();
    const auto model = dfs::test::model_file(
        {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, {{5, 5, 5}, {6, 5, 5}, {5, 6, 5}}});
    disk.put("/stage/PAK/asset-MISC.PAK", pack({{"textures/0781.qpm", indexed_texture(128)},
                                                {"textures/0708.qpm", indexed_texture(128)},
                                                {"textures/0709.qpm", indexed_texture(128)}}));
    auto refused = df::level::export_cursors("/stage");
    assert(refused.size() == 2 && refused[1].ends_with("The pack has no defs/disc.json"));
    disk.put("/stage/PAK/asset-OB.PAK", pack({{"ob/brick/brick.raw", model}}));
    df::level::export_open_files("/stage");
    refused = df::level::export_cursors("/stage");
    assert(refused == std::vector<std::string>{"ob/defend/crystals.raw: no such file in OB.PAK"});
    disk.put("/stage/PAK/asset-OB.PAK",
             pack({{"ob/brick/brick.raw", model}, {"ob/defend/crystals.raw", model}}));
    df::level::export_open_files("/stage");
    // The setup drops its copies of the packs before it makes the cursors.
    disk.files.erase("/stage/PAK/asset-OB.PAK");
    disk.files.erase("/stage/PAK/asset-MISC.PAK");
    assert(df::level::export_cursors("/stage").empty());
    for (const std::string &file : df::level::cursor_files()) {
        assert(disk.has(std::filesystem::path("/stage") / file));
    }
    const auto read = [&disk](std::string_view name) {
        const std::string bytes = disk.text("/stage/" + std::string(name));
        return Bytes(bytes.begin(), bytes.end());
    };
    // The brick is the whole model, and the crystal the one piece that stands apart.
    const auto brick = df::level::load_cursor(read, df::level::kBrickFiles);
    assert(brick.triangles.size() == 3 && brick.textures.size() == 2);
    const auto shard = df::level::load_cursor(read, df::level::kCrystalFiles);
    assert(shard.triangles.size() == 1 && shard.triangles[0].corners[0].place[0] == 5.0f);
    const auto texture = df::level::decode_albedo(indexed_texture(128));
    assert(df::png::decode(read("textures/cursor_crystal.png")).rgba[0] == texture.rgba[0]);
    // An edit stays, and a file that is gone comes back.
    disk.put("/stage/models/cursor_brick.obj", "edited");
    disk.put("/stage/textures/cursor_brick_clay.png", "edited");
    disk.files.erase("/stage/textures/cursor_brick_hollow.png");
    // A write that broke off before left this.
    disk.put("/stage/textures/cursor_brick_hollow.png.part", "half");
    assert(df::level::export_cursors("/stage").empty());
    assert(disk.text("/stage/models/cursor_brick.obj") == "edited");
    assert(df::png::decode(read("textures/cursor_brick_hollow.png")).rgba[0] == texture.rgba[0]);
    assert(!disk.has("/stage/textures/cursor_brick_hollow.png.part"));
}

} // namespace

/** Runs the cases from an index on, each a count after the last, so that they share the work. */
int main(int argc, char **argv) {
    assert(argc == 3);
    const std::array cases{the_clouds_are_read_from_their_pack,
                           the_menu_letters_are_read_from_the_disc,
                           cursor_pictures_are_decoded,
                           surfaces_and_uv2_are_fixed,
                           uv1_comes_from_the_disc,
                           alpha_comes_from_the_disc,
                           an_environment_mapped_chunk_takes_no_texture,
                           uv1_past_the_host_range_reads_as_zero,
                           textures_decode_to_rgba,
                           surfaces_split_where_they_must,
                           a_light_scene_round_trips,
                           light_comes_from_the_vertex_colors,
                           a_sun_comes_from_the_vertex_colors,
                           a_painted_light_file_round_trips,
                           live_rooms_stay_out_of_the_bake,
                           a_level_keeps_three_hundred_lights,
                           corrupt_records_are_refused,
                           the_levels_of_the_open_files_are_written,
                           the_cursors_of_the_packs_are_written};
    const size_t count = std::stoul(argv[2]);
    for (size_t i = std::stoul(argv[1]); i < cases.size(); i += count) {
        cases[i]();
    }
}
