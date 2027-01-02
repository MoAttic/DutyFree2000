// SPDX-License-Identifier: GPL-3.0-or-later
// The world space room path: a scene, bake and albedo made up in memory go through r_lighting and
// the GS bridge onto the software device, and the guest reads the color and the depth back.
#include "dfs_check.h"
#include "fakes/room_level.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_gs_gpu.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace dfs;
using namespace dfs::renderer;
using namespace dfs::test::room;

namespace {
constexpr int kWide = 64, kHigh = 32;
constexpr uint32_t kOtherRoom = 4;
constexpr int kZ16 = 0x32;
constexpr uint32_t kDepthBase = 0x3000;
/** The pixel in the middle of the target and the depth of the made up room there. */
constexpr sys::Rect kMiddle{kWide / 2, kHigh / 2, 1, 1};
constexpr int kMiddleDepth = 32767;
constexpr LightChoice kAuthentic{MOTECH_LIGHT_BACKEND_AUTHENTIC, false};
constexpr LightChoice kBaked{MOTECH_LIGHT_BACKEND_BAKED, false};
constexpr LightChoice kDynamic{MOTECH_LIGHT_BACKEND_TRACED, false};
/** The corner colors of the view in clip space, so the matrix of a view is the identity. */
constexpr float kIdentity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

test::SoftGpu *g_soft = nullptr;
/** The vertices that came with the lists since the last reset, and the static meshes made. */
size_t g_streamed = 0, g_meshes_made = 0;

/** Counts what a list brings and hands it to the device. */
int replay(void *, const MoTechGpuList *list) {
    g_streamed += list->vertex_count;
    g_meshes_made += static_cast<size_t>(
        std::count_if(list->commands, list->commands + list->command_count,
                      [](const auto &c) { return c.kind == MOTECH_GPU_CREATE_MESH; }));
    return g_soft->api().replay(g_soft->api().self, list);
}
void serve() {
    MoTechGpuApi counted = g_soft->api();
    counted.replay = replay;
    (void)sys::gpu_service(counted);
}

const MoTechLightSurface kGlass{kRoom, 0, kTexture, MOTECH_SURFACE_RECEIVE_SHADOW,
                                4,     6, kSquare,  kIndices};

/** The square twice on the same points: with the same winding from another corner, and wound the
 *  other way. */
const uint32_t kTwice[] = {0, 1, 2, 0, 2, 3, 1, 2, 0, 2, 3, 0};
const uint32_t kBothSides[] = {0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2};
const MoTechLightSurface kStacked{kRoom, 0,  kTexture, MOTECH_SURFACE_DEFAULT,
                                  4,     12, kSquare,  kTwice};
const MoTechLightSurface kTwoSided{kRoom, 0,  kTexture, MOTECH_SURFACE_DEFAULT,
                                   4,     12, kSquare,  kBothSides};

LightFiles reader(const Files &files) {
    return [&files](const std::string &name) -> std::optional<std::string> {
        const auto at = files.find(name);
        return at == files.end() ? std::nullopt : std::optional(at->second);
    };
}

GsTarget target() {
    GsTarget t{};
    t.zpsm = kZ16;
    t.fbw = 1;
    t.zbp = kDepthBase;
    t.sx1 = kWide - 1;
    t.sy1 = kHigh - 1;
    return t;
}

/** Starts an empty target and registry. */
void fresh() {
    registry_clear();
    gs_gpu_reset();
}

RoomFrame frame_of(std::vector<RoomScale> rooms = {}) {
    RoomFrame frame;
    std::copy(std::begin(kIdentity), std::end(kIdentity), std::begin(frame.view_projection));
    frame.rooms = std::move(rooms);
    return frame;
}

/** Builds a level, submits one pass of the room, draws it and gives the draws of its meshes. */
size_t show(const Made &made, int mode, uint32_t pass = kOpaquePass,
            std::vector<RoomScale> rooms = {}) {
    fresh();
    const Files files = files_of(made);
    LightLevel level;
    CHECK(load_light_level(kLevel, reader(files), level).empty());
    RoomWorld world;
    CHECK(build_room_world(level, mode, world).empty());
    const uint64_t id = submit_room(world, frame_of(std::move(rooms)), kRoom, pass);
    CHECK(id != 0);
    gs_gpu_native_draw(id, target(), {});
    return draw(id)->meshes.size();
}

/** Tells whether the middle of the target holds a color, within the rounding of two passes. */
bool middle_is(int r, int g, int b) {
    const auto pixels = gs_gpu_vram_needed(0, 0, 1, {kWide / 2, kHigh / 2, 1, 1});
    const uint32_t pixel = pixels.empty() ? 0 : pixels[0];
    const int got[] = {int(pixel & 255), int(pixel >> 8 & 255), int(pixel >> 16 & 255)};
    const bool same =
        std::abs(got[0] - r) <= 2 && std::abs(got[1] - g) <= 2 && std::abs(got[2] - b) <= 2;
    if (!same) {
        std::fprintf(stderr, "pixel is %d %d %d and not %d %d %d\n", got[0], got[1], got[2], r, g,
                     b);
    }
    return same;
}

/** The red of the target in the middle row. */
int red_at(int x) {
    const auto pixels = gs_gpu_vram_needed(0, 0, 1, {x, kHigh / 2, 1, 1});
    return pixels.empty() ? -1 : static_cast<int>(pixels[0] & 255);
}

/** Where the lights send what was painted, Baked shows the albedo times the lightmap and adds the
 *  light of the live room in its color. */
void baked_multiplies_the_albedo_by_the_lightmap() {
    const MoTechLightSceneLight fixed[] = {{sun(0.5f), 0}};
    const auto as_baked = evenly(0.5f, 0.25f, 0);
    CHECK(show({.lights = fixed, .painted = as_baked}, kBaked.mode) == 2);
    CHECK(middle_is(128, 64, 0));
    CHECK(show({.lights = fixed, .color = {255, 128, 255, 255}, .painted = as_baked},
               kBaked.mode) == 2);
    CHECK(middle_is(128, 32, 0));

    const MoTechLightSceneLight live[] = {{sun(0.5f), 0}, {sun(0.5f), kRoom}};
    const auto with_live = evenly(1, 0.75f, 0.5f);
    CHECK(show({.lights = live, .painted = with_live}, kBaked.mode, kOpaquePass,
               {{kRoom, {0.5f, 0.5f, 0.5f}}}) == 3);
    CHECK(middle_is(192, 128, 64));
    // A room that the guest animates no light of keeps the full color.
    CHECK(show({.lights = live, .painted = with_live}, kBaked.mode) == 3);
    CHECK(middle_is(255, 192, 128));
}

/** A night wall that its lights would brighten stays as dark as it was painted, and without the
 * tint of those lights. */
void a_night_wall_stays_dark() {
    const MoTechLightSceneLight lights[] = {{sun(0.5f), 0}, {sun(0.5f), kRoom}};
    const auto night = evenly(0.25f, 0.25f, 0.25f);
    CHECK(show({.lights = lights, .painted = night}, kBaked.mode) == 3);
    CHECK(middle_is(64, 64, 64));
    CHECK(show({.lights = lights, .painted = night, .baked = false}, kDynamic.mode) == 2);
    CHECK(middle_is(64, 64, 64));
    // The live light is dimmed alike, and still follows the animated color of its room.
    CHECK(show({.lights = lights, .painted = night, .baked = false}, kDynamic.mode, kOpaquePass,
               {{kRoom, {0.5f, 0.5f, 0.5f}}}) == 2);
    CHECK(middle_is(32, 32, 32));
    CHECK(show({.painted = evenly(0, 0, 0)}, kBaked.mode) == 2);
    CHECK(middle_is(0, 0, 0));
}

/** An opaque surface shows its live light whole, whatever the alpha of its texture. */
void live_light_is_added_whole() {
    const MoTechLightSceneLight live[] = {{sun(0.5f), kRoom}};
    CHECK(show({.lights = live, .color = {255, 255, 255, 128}, .baked = false}, kDynamic.mode) ==
          2);
    CHECK(middle_is(255, 255, 255));
}

/** Authentic draws the painted light in one pass and needs no bake. While the game tints the room
 *  it takes two, which together are the lesser of c and 15 + (c - 15) * f of 128. */
void authentic_tints_a_room_as_the_game_does() {
    const Made made{.painted = evenly(0.5f, 0.25f, 0.75f), .baked = false};
    CHECK(show(made, kAuthentic.mode) == 1);
    CHECK(middle_is(128, 64, 191));
    const RoomScale pulse{kRoom, {1, 1, 1}, {0.5f, 0.25f, 0, 1}};
    CHECK(show(made, kAuthentic.mode, kOpaquePass, {pulse}) == 2);
    CHECK(middle_is(79, 38, 30));
    // A channel darker than the floor keeps its light, and another room changes nothing here.
    const RoomScale out{kRoom, {0, 0, 0}, {0, 0, 0, 0}};
    CHECK(show({.painted = evenly(0.05f, 0.05f, 1), .baked = false}, kAuthentic.mode, kOpaquePass,
               {out}) == 2);
    CHECK(middle_is(13, 13, 30));
    CHECK(show(made, kAuthentic.mode, kOpaquePass, {{kOtherRoom, {0, 0, 0}, {0, 0, 0, 0}}}) == 1);
    CHECK(middle_is(128, 64, 191));
    // The game tints the alpha of a pane as well, so half of it is gone here.
    CHECK(show({.surface = kGlass, .baked = false}, kAuthentic.mode, kTranslucentPass,
               {{kRoom, {1, 1, 1}, {1, 1, 1, 0.5f}}}) == 2);
    CHECK(middle_is(128, 128, 128));
}

/** The vertices of a level go to the device once. Every later picture, also one in which the light
 *  of the room changed, streams none, and neither does the depth that the guest reads of it. */
void no_room_vertex_is_streamed_after_the_load() {
    const MoTechLightSceneLight lights[] = {{sun(0.5f), 0}, {sun(0.25f), kRoom}};
    const Files files = files_of({.lights = lights});
    for (const int mode : {kAuthentic.mode, kBaked.mode, kDynamic.mode}) {
        fresh();
        LightLevel level;
        CHECK(load_light_level(kLevel, reader(files), level).empty());
        RoomWorld world;
        CHECK(build_room_world(level, mode, world).empty());
        g_streamed = g_meshes_made = 0;
        for (const float share : {1.0f, 0.5f, 0.25f}) {
            const RoomScale room{kRoom, {share, share, share}, {share, share, share, share}};
            const uint64_t id = submit_room(world, frame_of({room}), kRoom, kOpaquePass);
            CHECK(id != 0);
            gs_gpu_native_draw(id, target(), {});
            CHECK(red_at(kWide / 2) > 0);
            const auto depth = gs_gpu_depth_needed(kZ16, kDepthBase, 1, kMiddle);
            CHECK(depth.size() == 1 && std::abs(int(depth[0]) - kMiddleDepth) <= 2);
        }
        CHECK(g_streamed == 0 && g_meshes_made == 1);
    }
}

/** A frame draws each room once, also when the guest reads its depth. The read adds one pass of one
 *  draw with four vertices, for one room and for many, and streams no vertex of a room. */
void a_depth_read_draws_no_room_again() {
    constexpr uint64_t kRoomVertices = 6, kShownVertices = 4;
    CHECK(show({.baked = false}, kAuthentic.mode) == 1);
    const uint64_t room = next_draw_id() - 1;
    (void)gs_gpu_depth_needed(kZ16, kDepthBase, 1, kMiddle);
    for (const uint64_t rooms : {1, 16, 200}) {
        g_streamed = 0;
        const sys::GpuCounters before = sys::gpu_counters();
        for (uint64_t i = 0; i < rooms; ++i) {
            gs_gpu_native_draw(room, target(), {});
        }
        const auto depth = gs_gpu_depth_needed(kZ16, kDepthBase, 1, kMiddle);
        const sys::GpuCounters after = sys::gpu_counters();
        CHECK(depth.size() == 1 && std::abs(int(depth[0]) - kMiddleDepth) <= 2);
        const uint64_t draws = after.draw_calls - before.draw_calls;
        const uint64_t vertices = after.vertices - before.vertices;
        std::printf("%d rooms and a depth read: %d passes, %d draws, %d vertices\n", int(rooms),
                    int(after.passes - before.passes), int(draws), int(vertices));
        CHECK(after.passes - before.passes == 2 && draws == rooms + 1);
        CHECK(vertices == rooms * kRoomVertices + kShownVertices && g_streamed == 0);
    }
}

/** A shadow painted over one side of a surface fades to its lit side in both modes. */
void a_painted_shadow_keeps_its_corners() {
    const Colors shadow{{{0, 0, 0}}, {{1, 1, 1}}, {{1, 1, 1}}, {{0, 0, 0}}};
    CHECK(show({.painted = shadow, .baked = false}, kDynamic.mode) == 1);
    CHECK(middle_is(129, 129, 129));
    CHECK(show({.painted = shadow, .bake = Bake::Dark}, kBaked.mode) == 2);
    CHECK(middle_is(129, 129, 129));
}

/** The light of another surface that touches it in the lightmap, here a shadow, does not show at
 * its edge. The lit half of a wide surface that lies partly in a baked shadow stays near its
 * painted light, where the lightmap alone would show 255, and the other half is darker. */
void a_half_shaded_surface_is_not_washed_out() {
    CHECK(show({.painted = evenly(0.5f, 0.5f, 0.5f), .bake = Bake::HalfShade}, kBaked.mode) == 2);
    const int lit = red_at(kWide / 8), shaded = red_at(kWide - kWide / 8);
    CHECK(lit > 130 && lit < 150);
    CHECK(shaded < 126 && shaded > 106);
}

/** Dynamic draws the painted light and needs no bake. Sunlit corners are brighter than 1. */
void dynamic_draws_the_painted_light() {
    const MoTechLightSceneLight lights[] = {{sun(0.25f), 0}, {sun(0.25f), 0}};
    CHECK(show({.lights = lights,
                .color = {255, 128, 255, 255},
                .painted = evenly(0.5f, 0.5f, 0.5f),
                .baked = false},
               kDynamic.mode) == 1);
    CHECK(middle_is(128, 64, 128));
    // Light of 1.5 on a half bright texture. A cut at 1 would show 128.
    CHECK(show({.color = {128, 128, 128, 255}, .painted = evenly(1.5f, 1.5f, 1.5f), .baked = false},
               kDynamic.mode) == 1);
    CHECK(middle_is(192, 192, 192));
}

/** Triangles that lie on each other add neither their ambient light nor their lightmap twice. */
void overlapping_surfaces_add_their_light_once() {
    CHECK(show({.surface = kStacked, .painted = evenly(0.75f, 0.5f, 0.25f)}, kBaked.mode) == 2);
    CHECK(middle_is(192, 128, 64));
    CHECK(show({.surface = kTwoSided, .painted = evenly(0.25f, 0.25f, 0.25f), .bake = Bake::Dark},
               kBaked.mode) == 2);
    CHECK(middle_is(64, 64, 64));
}

/** A surface of the translucent pass blends over what is there and writes no depth. */
void glass_blends_in_its_own_pass() {
    const MoTechLightSceneLight lights[] = {{sun(1.0f), 0}};
    CHECK(show({.surface = kGlass, .lights = lights, .color = {255, 255, 255, 128}, .baked = false},
               kDynamic.mode, kTranslucentPass) == 1);
    CHECK(middle_is(128, 128, 128));
    // A pane lies at the guest's own depth, so one on an environment mapped surface, which the
    // guest draws, shows over it. An opaque surface stays one step farther, under guest decals.
    CHECK(draw(next_draw_id() - 1)->meshes.front().guest_depth->near_z == 65535.0f);
    CHECK(show({.lights = lights, .baked = false}, kDynamic.mode) == 1);
    CHECK(draw(next_draw_id() - 1)->meshes.front().guest_depth->near_z == 65534.0f);
}

/** The painted alpha of a blended surface says how much it covers what is under it, so sand that
 *  thins out leaves the rubble below to be seen. An opaque surface covers all, whatever its alpha.
 */
void painted_alpha_thins_a_blended_surface() {
    const MoTechLightSceneLight lights[] = {{sun(1.0f), 0}};
    for (const int mode : {kBaked.mode, kDynamic.mode}) {
        const size_t passes = mode == kBaked.mode ? 2 : 1;
        for (const auto &[alpha, shown] : {std::pair{0.0f, 0}, {0.5f, 128}, {1.0f, 255}}) {
            CHECK(show({.surface = kGlass,
                        .lights = lights,
                        .painted = evenly(1, 1, 1, alpha),
                        .bake = Bake::Dark},
                       mode, kTranslucentPass) == passes);
            CHECK(middle_is(shown, shown, shown));
        }
        CHECK(show({.lights = lights, .painted = evenly(1, 1, 1, 0), .bake = Bake::Dark}, mode) ==
              passes);
        CHECK(middle_is(255, 255, 255));
    }
}

/** The depth of a room is the depth the guest would give the same point, one step farther:
 *  Z = 65534 - 65534 * z / w of the clip space, here half of it. */
void depth_is_that_of_the_guest() {
    const MoTechLightSceneLight lights[] = {{sun(1.0f), 0}};
    CHECK(show({.lights = lights, .baked = false}, kDynamic.mode) == 1);
    const auto depth = gs_gpu_depth_needed(kZ16, kDepthBase, 1, kMiddle);
    CHECK(depth.size() == 1 && std::abs(int(depth[0]) - kMiddleDepth) <= 2);
}

/** Two draws that differ only in their lightmap or in showing their depth stay two device calls. */
void lightmaps_keep_draws_apart() {
    MoTechGpuPipeline a{};
    a.lightmapped = 1;
    a.lightmap.texture = 1;
    MoTechGpuPipeline b = a;
    CHECK(sys::gpu_same_pipeline(a, b));
    b.lightmap.texture = 2;
    CHECK(!sys::gpu_same_pipeline(a, b));
    b = a;
    b.depth_color = 1;
    CHECK(!sys::gpu_same_pipeline(a, b));
    b = a;
    b.lightmapped = 0;
    CHECK(!sys::gpu_same_pipeline(a, b));
}

/** The host takes the rooms of a level it can draw, and says once why it cannot. */
void the_path_takes_a_level_it_can_draw() {
    fresh();
    const MoTechLightSceneLight lights[] = {{sun(0.5f), 0}};
    const Files files = files_of({.lights = lights});
    const Files none;
    RoomPath path;
    std::string why;
    // Authentic starts on a level without light data, so it says nothing of it.
    CHECK(!path.take(kAuthentic, kLevel, reader(none), why) && why.empty());
    CHECK(!path.take(kBaked, kLevel, reader(none), why));
    CHECK(why == "No baked lighting for this level yet");
    CHECK(!path.take(kBaked, kLevel, reader(none), why) && why.empty());
    CHECK(path.draw(kRoom, kOpaquePass) == 0);

    CHECK(path.take(kDynamic, kLevel, reader(files), why) && why.empty());
    dfs::sys::TickView at_tick{9, {}};
    std::copy(std::begin(kIdentity), std::end(kIdentity), std::begin(at_tick.view));
    path.view(kIdentity, at_tick, {});
    const uint64_t first = path.draw(kRoom, kOpaquePass);
    CHECK(first != 0 && draw(first) != nullptr);
    const auto &seen = draw(first)->meshes.front().tick_view;
    CHECK(seen && seen->tick == at_tick.tick && seen->view[0] == 1.0f);
    CHECK(path.draw(kRoom, kTranslucentPass) == 0 && path.draw(kOtherRoom, kOpaquePass) == 0);
    // A draw stays through the two ticks in which the guest may still send its list.
    CHECK(path.take(kDynamic, kLevel, reader(files), why) && draw(first) != nullptr);
    CHECK(path.take(kDynamic, kLevel, reader(files), why) && draw(first) != nullptr);
    CHECK(path.take(kDynamic, kLevel, reader(files), why) && draw(first) == nullptr);
    // A cleared registry has lost the level, so it is read again.
    registry_clear();
    CHECK(path.take(kDynamic, kLevel, reader(files), why));
    CHECK(path.draw(kRoom, kOpaquePass) != 0);
    CHECK(path.take(kAuthentic, kLevel, reader(files), why) && why.empty());
    CHECK(path.draw(kRoom, kOpaquePass) != 0);
    CHECK(!path.take(kAuthentic, std::nullopt, reader(files), why) && why.empty());
}

/** The names of draws and marks follow from the game alone. Two hosts that play the same ticks get
 *  the same ones, whatever either of them drew before. */
void names_hold_no_count_of_the_process() {
    const Files files = files_of({});
    std::vector<uint64_t> names[2];
    uint64_t first_ids[2] = {};
    for (size_t host = 0; host < 2; ++host) {
        fresh();
        first_ids[host] = next_draw_id();
        RoomPath path;
        std::string why;
        for (int tick = 0; tick < 3; ++tick) {
            CHECK(path.take(kAuthentic, kLevel, reader(files), why));
            for (int view = 0; view < 2; ++view) {
                path.view(kIdentity, {}, {});
                names[host].push_back(path.mark(WorldMark{}));
                names[host].push_back(path.draw(kRoom, kOpaquePass));
                names[host].push_back(path.mark(std::nullopt));
            }
        }
    }
    CHECK(first_ids[0] != first_ids[1] && names[0] == names[1]);
    for (const uint64_t name : names[1]) {
        CHECK((name & kDrawNameBit) && draw(name));
    }
    std::sort(names[0].begin(), names[0].end());
    CHECK(std::adjacent_find(names[0].begin(), names[0].end()) == names[0].end());
}

/** The game draws an environment mapped surface itself, so the host draws nothing over it. Its
 *  painted light is still its own, and a surface after it takes the colors that follow. */
void an_environment_mapped_surface_is_left_to_the_game() {
    const MoTechLightSurface reflective{
        kRoom, 0, df::level::kReflectionMaterial, MOTECH_SURFACE_DEFAULT, 4, 6, kSquare, kIndices};
    for (const int mode : {kBaked.mode, kDynamic.mode}) {
        fresh();
        LightLevel level;
        CHECK(load_light_level(kLevel, reader(files_of({.surface = reflective})), level).empty());
        RoomWorld world;
        CHECK(build_room_world(level, mode, world).empty());
        CHECK(submit_room(world, frame_of(), kRoom, kOpaquePass) == 0);
    }
}

/** What cannot be drawn says why and submits nothing. */
void refusals() {
    fresh();
    RoomWorld world;
    CHECK(build_room_world(LightLevel{}, kBaked.mode, world) == "No lighting data for this level");
    Files files = files_of({});
    files["levels/level7.albedo.bin"] = albedo_bytes({255, 255, 255, 255}, kTexture + 1);
    LightLevel level;
    CHECK(load_light_level(kLevel, reader(files), level).empty());
    CHECK(build_room_world(level, kBaked.mode, world) ==
          "The textures of this level do not match it");
    CHECK(!world.geometry);

    files = files_of({});
    for (const size_t count : {std::size(kSquare) - 1, std::size(kSquare) + 1}) {
        files["levels/level7.painted_light.bin"] = painted_bytes(Colors(count, {{1, 1, 1}}));
        LightLevel unmatched;
        CHECK(load_light_level(kLevel, reader(files), unmatched).empty());
        CHECK(build_room_world(unmatched, kBaked.mode, world) ==
              "The lighting data of this level does not match it");
    }

    files = files_of({});
    LightLevel good;
    CHECK(load_light_level(kLevel, reader(files), good).empty());
    CHECK(build_room_world(good, kBaked.mode, world).empty());
    registry_clear();
    CHECK(submit_room(world, frame_of(), kRoom, kOpaquePass) == 0);
    MeshDraw past_the_end;
    const Vertex corners[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    past_the_end.mesh = register_mesh(corners);
    past_the_end.material = register_material({});
    past_the_end.index_count = 3; // the mesh has no indices
    CHECK(submit_mesh(past_the_end) == 0 && submit_meshes({past_the_end}) == 0);
    CHECK(submit_meshes({}) == 0);
}
} // namespace

int main() {
    test_begin();
    test::SoftGpu soft;
    g_soft = &soft;
    sys::set_gpu_enqueue_hook(serve);
    sys::gpu_note_limits(soft.api());
    baked_multiplies_the_albedo_by_the_lightmap();
    a_night_wall_stays_dark();
    live_light_is_added_whole();
    authentic_tints_a_room_as_the_game_does();
    no_room_vertex_is_streamed_after_the_load();
    a_depth_read_draws_no_room_again();
    a_painted_shadow_keeps_its_corners();
    a_half_shaded_surface_is_not_washed_out();
    dynamic_draws_the_painted_light();
    overlapping_surfaces_add_their_light_once();
    glass_blends_in_its_own_pass();
    painted_alpha_thins_a_blended_surface();
    depth_is_that_of_the_guest();
    lightmaps_keep_draws_apart();
    the_path_takes_a_level_it_can_draw();
    names_hold_no_count_of_the_process();
    an_environment_mapped_surface_is_left_to_the_game();
    refusals();
    gs_gpu_reset();
    sys::set_gpu_enqueue_hook(nullptr);
    return test_finish();
}
