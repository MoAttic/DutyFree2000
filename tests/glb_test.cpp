// SPDX-License-Identifier: GPL-3.0-or-later
// The models, levels and animations of the disc as glb files and back, from made up files.
#include "level/anim_glb.h"
#include "level/glb.h"
#include "level/open_export.h"
#include "level/png.h"
#include "level/shape_glb.h"
#include "level/strips.h"
#include "shape_fixture.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace glb = df::glb;
using namespace dfs::test;
using df::level::ObTriangle;
using glb::Json;

/** The message of the std::runtime_error of a call, or nothing. */
std::string refused(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::runtime_error &e) {
        return e.what();
    }
    return {};
}

Bytes open_model(const Bytes &disc) {
    return df::level::open_shapes(disc, "model", df::level::model_shapes);
}
Bytes close_model(const glb::File &file) {
    return df::level::close_shapes(glb::write(file), "model", df::level::model_shapes);
}
Bytes open_level(const Bytes &disc) {
    return df::level::open_shapes(disc, "level", df::level::level_shapes);
}
Bytes close_level(const glb::File &file) {
    return df::level::close_shapes(glb::write(file), "level", df::level::level_shapes);
}

/** The node with a name. */
Json &node(glb::File &file, const std::string &name) {
    auto &nodes = file.json["nodes"];
    const auto at = std::ranges::find_if(nodes, [&](const Json &n) { return n["name"] == name; });
    assert(at != nodes.end());
    return *at;
}
/** The primitives of a node. */
Json &primitives(glb::File &file, const std::string &name) {
    return file.json["meshes"][node(file, name)["mesh"].get<size_t>()]["primitives"];
}
/** Changes a float of an accessor. */
void set_number(glb::File &file, const Json &accessor, size_t index, float value) {
    const Json &from = file.json["accessors"][accessor.get<size_t>()];
    const Json &view = file.json["bufferViews"][from["bufferView"].get<size_t>()];
    const size_t start = view["byteOffset"];
    std::memcpy(file.bytes.data() + start + index * 4, &value, sizeof value);
}

/** What a triangle looks like: the places of its corners from the lowest on, and its texture. */
using Look = std::vector<float>;
/** Every triangle of a mesh of an object file. */
std::vector<Look> looks(const Bytes &disc, const std::string &mesh) {
    glb::File file = glb::read(open_model(disc));
    std::vector<Look> out;
    for (const Json &primitive : primitives(file, mesh)) {
        const auto places = glb::numbers(file, primitive["attributes"]["POSITION"]).values;
        const auto corners = glb::numbers(file, primitive["indices"]).values;
        const std::string slot =
            file.json["materials"][primitive["material"].get<size_t>()]["name"];
        for (size_t i = 0; i < corners.size(); i += 3) {
            std::array<Vec, 3> t{};
            for (size_t c = 0; c < 9; ++c) {
                t[c / 3][c % 3] = float(places[size_t(corners[i + c / 3]) * 3 + c % 3]);
            }
            std::ranges::rotate(t, std::ranges::min_element(t));
            Look look{float(slot.back())};
            for (const Vec &corner : t) {
                look.insert(look.end(), corner.begin(), corner.end());
            }
            out.push_back(look);
        }
    }
    std::ranges::sort(out);
    return out;
}

/** Writes a primitive anew the way an editor does: other order, one list of corners. */
void sort_anew(glb::File &file, Json &primitive, bool keep_index) {
    const auto corners = glb::numbers(file, primitive["indices"]).values;
    const size_t count = corners.size();
    for (auto &[name, accessor] : primitive["attributes"].items()) {
        const auto held = glb::numbers(file, accessor);
        std::vector<float> values;
        for (const double corner : corners) {
            for (size_t i = 0; i < held.width; ++i) {
                values.push_back(float(held.values[(size_t(corner)) * held.width + i]));
            }
        }
        const std::array types{"SCALAR", "VEC2", "VEC3", "VEC4"};
        accessor =
            glb::add_floats(file, values, {glb::kFloat, types[held.width - 1], held.width, false});
    }
    primitive.erase("indices");
    if (!keep_index) {
        primitive["attributes"].erase("_INDEX");
    }
    assert(count % 3 == 0);
}

void a_glb_file_is_read_and_checked() {
    glb::File file = glb::empty();
    const std::vector<float> values{1, 2, 3, 4, 5, 6};
    const size_t accessor = glb::add_floats(file, values, {glb::kFloat, "VEC3", 3, false});
    const Bytes bytes = glb::write(file);
    const glb::File back = glb::read(bytes);
    assert(glb::numbers(back, accessor).values == (std::vector<double>{1, 2, 3, 4, 5, 6}));
    assert(back.json["accessors"][0]["max"][0] == 4.0f);
    for (size_t size = 0; size < bytes.size(); ++size) {
        const Bytes torn(bytes.begin(), bytes.begin() + std::ptrdiff_t(size));
        assert(!refused([&] { (void)glb::read(torn); }).empty());
    }
    file.json["accessors"][0]["count"] = 3;
    assert(!refused([&] { (void)glb::numbers(file, 0); }).empty());
    assert(!refused([&] { (void)glb::numbers(file, 1); }).empty());
    file.json["extensionsRequired"] = Json::array({"KHR_draco_mesh_compression"});
    assert(!refused([&] { (void)glb::read(glb::write(file)); }).empty());
    for (const Bytes &part : {Bytes{}, Bytes{1}, Bytes{1, 2}, Bytes{255, 0, 7, 9}}) {
        assert(glb::from_base64(glb::base64(part)) == part);
    }
}

void nodes_are_placed_by_their_parents() {
    glb::File file = glb::empty();
    file.json["scenes"][0]["nodes"] = Json::array({0});
    file.json["nodes"] = Json::parse(R"([{"children":[1],"translation":[1,2,3]},
        {"rotation":[0,0,0.70710678,0.70710678],"scale":[2,2,2]}])");
    const auto placed = glb::placed_nodes(file);
    assert(placed.size() == 2 && placed[1].moved && placed[1].world[12] == 1);
    // A quarter turn takes x to y.
    assert(std::fabs(placed[1].world[1] - 2) < 1e-6 && std::fabs(placed[1].world[0]) < 1e-6);
    file.json["nodes"][1]["children"] = Json::array({0});
    assert(!refused([&] { (void)glb::placed_nodes(file); }).empty());
}

/** An object file with a color above full, an infinity and an odd fourth number. */
Bytes odd_object(uint32_t &places) {
    Bytes disc = object_file();
    const uint32_t part = get(disc, 4) - 160;
    places = get(disc, part + 24);
    put(disc, get(disc, part + 28) + 16, 0x7f800000u);
    put(disc, get(disc, part + 28) + 12, 5);
    put(disc, get(disc, part + 32) + 8, 0xff804020u);
    return disc;
}

void an_untouched_model_comes_back_whole() {
    uint32_t places = 0;
    const Bytes disc = odd_object(places);
    glb::File file = glb::read(open_model(disc));
    assert(close_model(file) == disc);
    assert(file.json["nodes"].size() == 2 && file.json["nodes"][1]["name"] == "part 1 blend");
    const Json first = primitives(file, "part 0")[0];
    // 0x10, 0x20 and 0x40 of 128 show as 32, 64 and 128 of 255.
    const auto color = glb::numbers(file, first["attributes"]["COLOR_0"]).values;
    assert(std::lround(color[0] * 255) == 32 && color[3] == 1.0);
    assert(glb::numbers(file, first["indices"]).values.size() == 32 * 3);
    assert(file.json["materials"][0]["name"] == "texture 0070");
    // The corners stay the same ones when an editor splits and sorts them.
    for (Json &primitive : primitives(file, "part 0")) {
        sort_anew(file, primitive, true);
    }
    assert(close_model(file) == disc);
}

void a_moved_corner_changes_only_itself() {
    uint32_t places = 0;
    const Bytes disc = odd_object(places);
    glb::File file = glb::read(open_model(disc));
    set_number(file, primitives(file, "part 0")[0]["attributes"]["POSITION"], 4, 9.5f);
    Bytes expected = disc;
    put(expected, places + 16, std::bit_cast<uint32_t>(9.5f));
    assert(close_model(file) == expected);
    // A node that was moved moves its corners.
    node(file, "part 1 blend")["translation"] = {0, 0, 1};
    const Bytes moved = close_model(file);
    assert(moved.size() == disc.size() && looks(moved, "part 1 blend")[0][3] == 3);
    set_number(file, primitives(file, "part 0")[0]["attributes"]["POSITION"], 4,
               std::numeric_limits<float>::infinity());
    assert(!refused([&] { (void)close_model(file); }).empty());
}

/** Checks that every chunk fits into the vector unit and starts where the game can send it. */
void check_chunks(const Bytes &disc) {
    for (const auto &set : df::level::read_sets(disc, get(disc, 4))) {
        const bool skinned = set.chunks[0].format == 4;
        assert(set.from.places % 16 == 0 && set.from.packets % 16 == 0 &&
               set.from.coords % 16 == 0);
        for (const auto &chunk : set.chunks) {
            assert(chunk.vertices <= (skinned ? 36u : 64u) &&
                   chunk.packets <= (skinned ? 32u : 24u));
            assert(chunk.first_vertex % 4 == 0);
            assert(get(disc, set.from.packets + chunk.first_packet * 16 + 4) == 0x1234u);
        }
    }
}

void other_triangles_get_new_strips() {
    const Bytes disc = object_file();
    glb::File file = glb::read(open_model(disc));
    // Without the numbers of its corners a mesh is always drawn anew.
    for (Json &primitive : primitives(file, "part 0")) {
        sort_anew(file, primitive, false);
    }
    Bytes drawn = close_model(file);
    assert(drawn != disc && drawn.size() == disc.size());
    check_chunks(drawn);
    assert(looks(drawn, "part 0") == looks(disc, "part 0"));
    assert(looks(drawn, "part 1 blend") == looks(disc, "part 1 blend"));
    // Two triangles less, and the first texture everywhere.
    Json &parts = primitives(file, "part 0");
    for (auto &[name, accessor] : parts[1]["attributes"].items()) {
        file.json["accessors"][accessor.get<size_t>()]["count"] = 6;
    }
    parts[1]["material"] = parts[0]["material"];
    drawn = close_model(file);
    check_chunks(drawn);
    const auto seen = looks(drawn, "part 0");
    assert(seen.size() == 34 && seen.front()[0] == seen.back()[0]);
    // A part that was deleted draws nothing, and the file still opens.
    file.json["scenes"][0]["nodes"].erase(0);
    drawn = close_model(file);
    assert(glb::read(open_model(drawn)).json["nodes"].size() == 1);
    assert(looks(drawn, "part 1 blend") == looks(disc, "part 1 blend"));
}

void a_mirrored_node_turns_its_triangles() {
    const Bytes disc = object_file();
    glb::File file = glb::read(open_model(disc));
    node(file, "part 1 blend")["scale"] = {-1, 1, 1};
    const Bytes drawn = close_model(file);
    glb::File back = glb::read(open_model(drawn));
    const Json primitive = primitives(back, "part 1 blend")[0];
    const auto places = glb::numbers(back, primitive["attributes"]["POSITION"]).values;
    const auto normals = glb::numbers(back, primitive["attributes"]["NORMAL"]).values;
    const auto corners = glb::numbers(back, primitive["indices"]).values;
    const auto at = [&](size_t corner, size_t axis) {
        return places[size_t(corners[corner]) * 3 + axis];
    };
    const double z = (at(1, 0) - at(0, 0)) * (at(2, 1) - at(0, 1)) -
                     (at(1, 1) - at(0, 1)) * (at(2, 0) - at(0, 0));
    const auto before = looks(disc, "part 1 blend")[0];
    const double old = (before[4] - before[1]) * (before[8] - before[2]) -
                       (before[5] - before[2]) * (before[7] - before[1]);
    assert(z * old > 0 && normals[2] == 1 && at(0, 0) <= 0);
}

void edits_that_do_not_fit_are_refused() {
    const Bytes disc = object_file();
    const glb::File good = glb::read(open_model(disc));
    glb::File file = good;
    Json &primitive = primitives(file, "part 1 blend")[0];
    const auto grown = [&] {
        std::vector<float> places;
        for (int i = 0; i < 3 * 60; ++i) {
            places.insert(places.end(), {float(i), float(i % 3), float(i % 7)});
        }
        return places;
    }();
    primitive.erase("indices");
    Json &attributes = primitive["attributes"];
    attributes.erase("_INDEX");
    attributes.erase("COLOR_0");
    const std::vector<float> flat(180 * 2), up(180 * 3, 0.5f), none(180);
    attributes["POSITION"] = glb::add_floats(file, grown, {glb::kFloat, "VEC3", 3, false});
    attributes["NORMAL"] = glb::add_floats(file, up, {glb::kFloat, "VEC3", 3, false});
    attributes["TEXCOORD_0"] = glb::add_floats(file, flat, {glb::kFloat, "VEC2", 2, false});
    attributes["_BIND"] = glb::add_floats(file, none, {});
    assert(refused([&] { (void)close_model(file); }).find("do not fit") != std::string::npos);
    attributes.erase("_BIND");
    assert(refused([&] { (void)close_model(file); }).find("_BIND") != std::string::npos);

    const std::vector<std::function<void(glb::File &)>> edits{
        [](glb::File &f) { f.json["scenes"][0].erase("extras"); },
        [](glb::File &f) { f.json["scenes"][0]["extras"]["dutyfree2000"]["kind"] = "level"; },
        [](glb::File &f) { f.json["scenes"][0]["extras"]["dutyfree2000"]["rest"] = "AAAAAAAA"; },
        [](glb::File &f) { f.json["scenes"][0]["extras"]["dutyfree2000"]["size"] = 12; },
        [](glb::File &f) { node(f, "part 0")["name"] = "Cube"; },
        [](glb::File &f) { node(f, "part 0")["name"] = "part 1 blend"; },
        [](glb::File &f) { f.json["materials"][0].erase("extras"); },
        [](glb::File &f) { f.json["materials"][0]["extras"]["slot"] = "7"; },
        [](glb::File &f) { primitives(f, "part 0")[0]["mode"] = 5; }};
    for (const auto &edit : edits) {
        glb::File changed = good;
        edit(changed);
        assert(!refused([&] { (void)close_model(changed); }).empty());
    }
}

void broken_disc_files_are_refused() {
    const Bytes model = object_file(), level = level_file(), moves = animation_file();
    for (size_t size = 0; size < 600; size += 20) {
        const auto torn = [&](const Bytes &from) {
            return Bytes(from.begin(), from.begin() + std::ptrdiff_t(size));
        };
        assert(!refused([&] { (void)open_model(torn(model)); }).empty());
        assert(!refused([&] { (void)open_level(torn(level)); }).empty());
        assert(size + 12 >= moves.size() ||
               !refused([&] { (void)df::level::open_animation(torn(moves)); }).empty());
    }
}

void a_level_shows_its_rooms() {
    const Bytes disc = level_file();
    glb::File file = glb::read(open_level(disc));
    assert(close_level(file) == disc);
    const Json room = node(file, "room 1");
    assert(room["children"].size() == 4);
    assert(glb::numbers(file, primitives(file, "room 1 walls")[0]["indices"]).values.size() == 6);
    const uint32_t rooms = get(disc, 4), portal = get(disc, get(disc, 8) + 4);
    // A corner of the floor sinks, and the room reaches down to it.
    set_number(file, primitives(file, "room 1 floors")[0]["attributes"]["POSITION"], 1, -5);
    Bytes changed = close_level(file);
    Bytes expected = disc;
    put(expected, get(disc, get(disc, rooms + 52)) + 12, std::bit_cast<uint32_t>(-5.0f));
    put(expected, rooms + 68, std::bit_cast<uint32_t>(-5.0f));
    assert(changed == expected);
    // A portal that stands up keeps the side it faced.
    node(file, "portals")["rotation"] = {std::sqrt(0.5), 0, 0, std::sqrt(0.5)};
    changed = close_level(file);
    assert(std::fabs(get_float(changed, portal + 16) - 1) < 1e-5f ||
           std::fabs(get_float(changed, portal + 16) + 1) < 1e-5f);
    assert(std::fabs(get_float(changed, portal + 12)) < 1e-5f);
}

void the_polygons_of_a_level_keep_their_corners() {
    const glb::File good = glb::read(open_level(level_file()));
    glb::File file = good;
    sort_anew(file, primitives(file, "room 1 walls")[0], true);
    assert(close_level(file) == level_file());
    // The third corner is the top of the far end, which stands above its foot.
    file = good;
    set_number(file, primitives(file, "room 1 walls")[0]["attributes"]["POSITION"], 6, 8);
    assert(refused([&] { (void)close_level(file); }).find("room 1 walls") != std::string::npos);
    file = good;
    primitives(file, "room 1 floors")[0]["attributes"].erase("_INDEX");
    sort_anew(file, primitives(file, "room 1 floors")[0], false);
    assert(refused([&] { (void)close_level(file); }).find("may move") != std::string::npos);
}

void a_picture_inside_a_model_is_shown() {
    Bytes disc = object_file();
    const std::string head = "Q6\n2 1\n255\n";
    const uint32_t picture = grow(disc, head.size() + 8);
    std::ranges::copy(head, disc.begin() + picture);
    std::ranges::copy(Bytes{1, 2, 3, 128, 4, 5, 6, 128},
                      disc.begin() + std::ptrdiff_t(picture + head.size()));
    const uint32_t list = get(disc, 0);
    put(disc, list, picture);
    put(disc, list + 12, 0x10000000u);
    glb::File file = glb::read(open_model(disc));
    assert(file.json["images"].size() == 1 && close_model(file) == disc);
    const auto view = file.json["images"][0]["bufferView"].get<size_t>();
    auto painted = df::png::decode(glb::view(file, view));
    painted.rgba[0] = 200;
    file.json["images"][0]["bufferView"] = glb::add_view(file, df::png::encode(painted));
    const Bytes changed = close_model(file);
    assert(changed[picture + head.size()] == 200 && changed.size() == disc.size());
    painted = {2, 2, Bytes(16, 9)};
    file.json["images"][0]["bufferView"] = glb::add_view(file, df::png::encode(painted));
    assert(refused([&] { (void)close_model(file); }).find("more pixels") != std::string::npos);
}

/** The accessor of the values or of the times of a channel. */
size_t output_of(glb::File &file, size_t channel, const char *end = "output") {
    const Json &animation = file.json["animations"][0];
    return animation["samplers"][animation["channels"][channel]["sampler"].get<size_t>()][end];
}

void an_animation_comes_back_whole() {
    const Bytes disc = animation_file();
    glb::File file = glb::read(df::level::open_animation(disc));
    const auto close = [&](size_t most) {
        return df::level::close_animation(glb::write(file), most);
    };
    assert(close(disc.size()) == disc);
    assert(file.json["animations"][0]["channels"].size() == 8);
    const auto times = glb::numbers(file, output_of(file, 6, "input")).values;
    assert(times.size() == 3 && std::fabs(times[2] - 10.0 / 60) < 1e-6);
    // The second key of the last track moves. Its samples are its last 84 bytes and a gap of 12.
    set_number(file, Json(output_of(file, 6)), 3, 6.5f);
    Bytes expected = disc;
    put(expected, disc.size() - 96 + 28, std::bit_cast<uint32_t>(6.5f));
    assert(close(disc.size()) == expected);
}

void changed_keys_lay_the_animation_out_anew() {
    const Bytes disc = animation_file();
    glb::File file = glb::read(df::level::open_animation(disc));
    const auto close = [&](size_t most) {
        return df::level::close_animation(glb::write(file), most);
    };
    // The last key goes from every curve, so the animation ends at frame 4.
    for (Json &accessor : file.json["accessors"]) {
        accessor["count"] = std::min(accessor["count"].get<size_t>(), size_t{2});
    }
    const Bytes shorter = close(disc.size());
    assert(shorter.size() < disc.size() && get(shorter, 0) == 5 && get(shorter, 4) == 2);
    assert(get(shorter, 12) == 77 && get(shorter, 52) == 4);
    assert(get(shorter, 64 + 32) == 101 && get(shorter, 64 + 96 + 4) == 8);
    glb::File again = glb::read(df::level::open_animation(shorter));
    assert(df::level::close_animation(glb::write(again), shorter.size()) == shorter);
    // A track that stood still moves now, which takes more bytes than the disc has.
    file = glb::read(df::level::open_animation(disc));
    Json &animation = file.json["animations"][0];
    const size_t mover = animation["channels"][4]["sampler"];
    animation["channels"][0]["sampler"] = mover;
    assert(refused([&] { (void)close(disc.size()); }).find("fewer keys") != std::string::npos);
    const Bytes larger = close(disc.size() + 64);
    assert(get(larger, 64 + 4) == 4 && get(larger, 0) == 11);
    animation["samplers"][mover]["interpolation"] = "STEP";
    assert(!refused([&] { (void)close(9999); }).empty());
    node(file, "track 2")["name"] = "bone";
    assert(refused([&] { (void)close(9999); }).find("track 2") != std::string::npos);
}

void strips_keep_every_triangle() {
    std::vector<ObTriangle> triangles;
    for (uint32_t i = 0; i < 100; ++i) {
        const uint32_t at = i / 10 * 11 + i % 10;
        triangles.push_back({at, at + 1, at + 11});
        triangles.push_back({at + 1, at + 12, at + 11});
    }
    const auto turned = [](ObTriangle t) {
        std::ranges::rotate(t, std::ranges::min_element(t));
        return t;
    };
    std::vector<ObTriangle> found;
    size_t corners = 0;
    const auto strips = df::level::strips_of(triangles, 24);
    for (const auto &strip : strips) {
        assert(strip.corners.size() >= 3 && strip.corners.size() <= 24);
        corners += strip.corners.size();
        uint32_t flip = strip.flip ? 1 : 0;
        for (size_t i = 0; i + 2 < strip.corners.size(); ++i, flip ^= 1u) {
            found.push_back(turned(
                {strip.corners[i], strip.corners[i + 1 + flip], strip.corners[i + 2 - flip]}));
        }
    }
    std::ranges::sort(found);
    std::ranges::sort(triangles);
    assert(found == triangles && corners < 200 + 2 * strips.size() + 1 && strips.size() <= 20);
    assert(df::level::strips_of({{1, 1, 2}}, 24).empty());
}

void the_kinds_convert_both_ways() {
    const std::map<std::string, std::pair<std::string, Bytes>> files{
        {"ob/chrs/chr01.raw", {"models/chrs/chr01.glb", object_file()}},
        {"front/data/fe_chrs/chr01.raw", {"models/front/data/fe_chrs/chr01.glb", object_file()}},
        {"ob/tile1_2/tile1_2.raw", {"models/tile1_2/tile1_2.glb", level_file()}},
        {"ob/tile1_2/mini1_2.raw", {"models/tile1_2/mini1_2.glb", object_file()}},
        {"bg/level3/level3.raw", {"levels/level3/level3.glb", level_file()}},
        {"anim/data/run.raw", {"models/anim/data/run.glb", animation_file()}}};
    for (const auto &[name, expected] : files) {
        const auto place = df::level::open_place(name);
        assert(place.path == expected.first);
        const auto open = place.kind->open(expected.second);
        assert(std::ranges::all_of(
            open.note, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }));
        assert(place.kind->close(open.bytes, open.note) == expected.second);
        assert(!refused([&] { (void)place.kind->close(open.bytes, "other"); }).empty());
        assert(!refused([&] { (void)place.kind->open(Bytes(40)); }).empty());
    }
}
} // namespace

/** Runs one shard of the cases: its number and the count of shards. */
int main(int argc, char **argv) {
    assert(argc == 3);
    const std::array cases{other_triangles_get_new_strips,
                           the_kinds_convert_both_ways,
                           edits_that_do_not_fit_are_refused,
                           a_moved_corner_changes_only_itself,
                           a_glb_file_is_read_and_checked,
                           nodes_are_placed_by_their_parents,
                           an_untouched_model_comes_back_whole,
                           a_mirrored_node_turns_its_triangles,
                           broken_disc_files_are_refused,
                           a_level_shows_its_rooms,
                           the_polygons_of_a_level_keep_their_corners,
                           a_picture_inside_a_model_is_shown,
                           an_animation_comes_back_whole,
                           changed_keys_lay_the_animation_out_anew,
                           strips_keep_every_triangle};
    const size_t count = std::stoul(argv[2]);
    for (size_t i = std::stoul(argv[1]); i < cases.size(); i += count) {
        cases[i]();
    }
}
