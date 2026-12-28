// SPDX-License-Identifier: GPL-3.0-or-later
// The world space room path: a scene and bake made up in memory go through r_lighting and the GS
// bridge onto the software device, and the guest reads the light back.
#include "dfs_check.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_rooms.h"
#include <cstdlib>
#include <map>
#include <numbers>

using namespace dfs;
using namespace dfs::renderer;

namespace {
constexpr int kWide = 64, kHigh = 32;
constexpr uint32_t kLevel = 7, kRoom = 3, kOtherRoom = 4;
constexpr LightChoice kAuthentic{MOTECH_LIGHT_BACKEND_AUTHENTIC, false};
constexpr LightChoice kBaked{MOTECH_LIGHT_BACKEND_BAKED, false};
constexpr LightChoice kDynamic{MOTECH_LIGHT_BACKEND_TRACED, false};
/** The corner colors of the view in clip space, so the matrix of a view is the identity. */
constexpr float kIdentity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

test::SoftGpu *g_soft = nullptr;
void serve() {
    (void)sys::gpu_service(g_soft->api());
}

/** A square over the whole view, facing +z, with uv2 across its own lightmap. */
const MoTechLightVertex kSquare[] = {{{-1, -1, 0.5f}, {0, 0, 1}, {0, 0}},
                                     {{1, -1, 0.5f}, {0, 0, 1}, {1, 0}},
                                     {{1, 1, 0.5f}, {0, 0, 1}, {1, 1}},
                                     {{-1, 1, 0.5f}, {0, 0, 1}, {0, 1}}};
const uint32_t kIndices[] = {0, 1, 2, 0, 2, 3};
const MoTechLightSurface kSurface{kRoom,    0, 0, MOTECH_SURFACE_DEFAULT, 4, 6, kSquare,
                                  kIndices};

/** A light from +z that gives a facing surface `level` of irradiance. */
MoTechLight sun(float level) {
    MoTechLight light{};
    light.type = MOTECH_LIGHT_DIRECTIONAL;
    light.direction = {0, 0, -1};
    light.color = {1, 1, 1};
    light.intensity = level * std::numbers::pi_v<float>;
    return light;
}

std::string scene_bytes(std::span<const MoTechLightSceneLight> lights) {
    const MoTechLightScene scene{&kSurface, lights.data(), 1,
                                 static_cast<uint32_t>(lights.size())};
    size_t size = 0;
    CHECK(motech_light_scene_write(&scene, MOTECH_LIGHT_FILE_BINARY, nullptr, 0, &size) ==
          MOTECH_OK);
    std::string out(size, '\0');
    CHECK(motech_light_scene_write(&scene, MOTECH_LIGHT_FILE_BINARY,
                                   reinterpret_cast<uint8_t *>(out.data()), size,
                                   &size) == MOTECH_OK);
    return out;
}

/** A 4 by 2 RGBM8 atlas at range 2: blue on the left, and on the right the rectangle of the
 *  square, which holds 0.5 red and 0.25 green. */
std::string bake_bytes() {
    static const uint8_t texels[] = {0,   0,   255, 255, 0,   0,   255, 255,
                                     255, 128, 0,   64,  255, 128, 0,   64,
                                     0,   0,   255, 255, 0,   0,   255, 255,
                                     255, 128, 0,   64,  255, 128, 0,   64};
    const MoTechLightImage image{MOTECH_LIGHT_ENCODING_RGBM8, 4, 2, sizeof(texels), 2, texels};
    const MoTechLightBinding binding{kRoom, 0, 0, 2, 0, 2, 2,
                                     motech_light_surface_layout(&kSurface)};
    const MoTechLightBake bake{&image, &binding, 1, 1};
    size_t size = 0;
    CHECK(motech_light_bake_write(&bake, MOTECH_LIGHT_FILE_BINARY, nullptr, 0, &size) == MOTECH_OK);
    std::string out(size, '\0');
    CHECK(motech_light_bake_write(&bake, MOTECH_LIGHT_FILE_BINARY,
                                  reinterpret_cast<uint8_t *>(out.data()), size,
                                  &size) == MOTECH_OK);
    return out;
}

LightLevel level_of(std::span<const MoTechLightSceneLight> lights, bool baked = true) {
    std::map<std::string, std::string> files{{"levels/level7.light_scene.bin", scene_bytes(lights)}};
    if (baked) {
        files["levels/level7.light_bake.bin"] = bake_bytes();
    }
    LightLevel level;
    CHECK(load_light_level(
              kLevel,
              [&files](const std::string &name) -> std::optional<std::string> {
                  const auto at = files.find(name);
                  return at == files.end() ? std::nullopt : std::optional(at->second);
              },
              level)
              .empty());
    return level;
}

GsTarget target() {
    GsTarget t{};
    t.zpsm = 0x30;
    t.fbw = 1;
    t.zbp = 0x3000;
    t.sx1 = kWide - 1;
    t.sy1 = kHigh - 1;
    return t;
}

RoomView view_of(std::span<const uint32_t> rooms) {
    RoomView view{};
    std::copy(std::begin(kIdentity), std::end(kIdentity), std::begin(view.view_projection));
    view.rooms = rooms;
    return view;
}

/** Starts an empty target and registry. */
void fresh() {
    registry_clear();
    gs_gpu_reset();
}

/** Submits and draws one view, and gives the number of draws. */
size_t show(const LightLevel &level, const LightChoice &choice, const LightFrameInput &input,
            std::span<const uint32_t> rooms) {
    RoomWorld world;
    CHECK(build_room_world(level, world).empty());
    CHECK(world.surfaces.size() == 1 && world.surfaces[0].room == kRoom);
    std::vector<uint64_t> ids;
    CHECK(submit_rooms(world, {level, choice, input}, view_of(rooms), ids).empty());
    for (const uint64_t id : ids) {
        gs_gpu_native_draw(id, target(), {});
    }
    return ids.size();
}

/** Tells whether the middle of the target holds a color, within the rounding of two passes. */
bool middle_is(int r, int g, int b) {
    const auto pixels = gs_gpu_vram_needed(0, 0, 1, {kWide / 2, kHigh / 2, 1, 1});
    const uint32_t pixel = pixels.empty() ? 0 : pixels[0];
    const int got[] = {int(pixel & 255), int(pixel >> 8 & 255), int(pixel >> 16 & 255)};
    const bool same = std::abs(got[0] - r) <= 2 && std::abs(got[1] - g) <= 2 &&
                      std::abs(got[2] - b) <= 2;
    if (!same) {
        std::fprintf(stderr, "pixel is %d %d %d and not %d %d %d\n", got[0], got[1], got[2], r, g,
                     b);
    }
    return same;
}

/** Baked shows the lightmap of the surface and adds the light of the live room in its color. */
void baked_draws_the_lightmap_and_room_light() {
    const uint32_t rooms[] = {kRoom};
    const MoTechLightSceneLight fixed[] = {{sun(0.5f), 0}};
    fresh();
    CHECK(show(level_of(fixed), kBaked, {}, rooms) == 1);
    CHECK(middle_is(128, 64, 0));

    const MoTechLightSceneLight live[] = {{sun(0.5f), 0}, {sun(0.5f), kRoom}};
    const RoomScale colors[] = {{kRoom, {0.5f, 0.5f, 0.5f}}};
    LightFrameInput input;
    input.rooms = colors;
    fresh();
    CHECK(show(level_of(live), kBaked, input, rooms) == 2);
    CHECK(middle_is(192, 128, 64));
}

/** Dynamic lights every light at the vertices and needs no bake. */
void dynamic_lights_the_vertices() {
    const uint32_t rooms[] = {kRoom};
    const MoTechLightSceneLight lights[] = {{sun(0.25f), 0}, {sun(0.25f), 0}};
    fresh();
    CHECK(show(level_of(lights, false), kDynamic, {}, rooms) == 1);
    CHECK(middle_is(128, 128, 128));
}

/** A room that is not seen draws nothing. */
void unseen_rooms_are_left_out() {
    const uint32_t rooms[] = {kOtherRoom};
    fresh();
    CHECK(show(level_of({}), kBaked, {}, rooms) == 0);
}

/** What cannot be drawn says why and submits nothing. */
void refusals() {
    const uint32_t rooms[] = {kRoom};
    const MoTechLightSceneLight live[] = {{sun(0.5f), kRoom}};
    const LightLevel level = level_of(live);
    const LightLevel unbaked = level_of(live, false);
    fresh();
    RoomWorld world;
    CHECK(build_room_world(LightLevel{}, world) == "No lighting data for this level");
    CHECK(world.surfaces.empty());
    CHECK(build_room_world(level, world).empty());
    std::vector<uint64_t> ids;
    CHECK(submit_rooms(world, {level, kAuthentic, {}}, view_of(rooms), ids) ==
          "Authentic lighting is drawn by the GS path");
    CHECK(submit_rooms(world, {unbaked, kBaked, {}}, view_of(rooms), ids) ==
          "No baked lighting for this level yet");
    CHECK(submit_rooms(world, {level, kBaked, {}}, view_of(rooms), ids) ==
          "No color for the light of room 3");
    registry_clear();
    const RoomScale colors[] = {{kRoom, {1, 1, 1}}};
    LightFrameInput input;
    input.rooms = colors;
    CHECK(submit_rooms(world, {level, kBaked, input}, view_of(rooms), ids) ==
          "The geometry of this level is no longer registered");
    CHECK(ids.empty());
    MeshDraw short_colors;
    const Vertex corners[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    short_colors.mesh = register_mesh(corners);
    short_colors.material = register_material({});
    short_colors.colors.resize(2);
    CHECK(submit_mesh(short_colors) == 0);
}
} // namespace

int main() {
    test_begin();
    test::SoftGpu soft;
    g_soft = &soft;
    sys::set_gpu_enqueue_hook(serve);
    sys::gpu_note_limits(soft.api());
    baked_draws_the_lightmap_and_room_light();
    dynamic_lights_the_vertices();
    unseen_rooms_are_left_out();
    refusals();
    gs_gpu_reset();
    sys::set_gpu_enqueue_hook(nullptr);
    return test_finish();
}
