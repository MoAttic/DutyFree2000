// SPDX-License-Identifier: GPL-3.0-or-later
// The world space room path: a scene, bake and albedo made up in memory go through r_lighting and
// the GS bridge onto the software device, and the guest reads the color and the depth back.
#include "dfs_check.h"
#include "fakes/soft_gpu.h"
#include "level/level_light.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_rooms.h"
#include <cstdlib>
#include <map>

using namespace dfs;
using namespace dfs::renderer;

namespace {
constexpr int kWide = 64, kHigh = 32;
constexpr uint32_t kLevel = 7, kRoom = 3, kOtherRoom = 4, kTexture = 5;
constexpr int kZ16 = 0x32;
constexpr uint32_t kDepthBase = 0x3000;
constexpr LightChoice kAuthentic{MOTECH_LIGHT_BACKEND_AUTHENTIC, false};
constexpr LightChoice kBaked{MOTECH_LIGHT_BACKEND_BAKED, false};
constexpr LightChoice kDynamic{MOTECH_LIGHT_BACKEND_TRACED, false};
/** The corner colors of the view in clip space, so the matrix of a view is the identity. */
constexpr float kIdentity[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

test::SoftGpu *g_soft = nullptr;
void serve() {
    (void)sys::gpu_service(g_soft->api());
}

/** A square over the whole view at half the clip depth, facing +z, with uv2 across its own
 *  lightmap. */
const MoTechLightVertex kSquare[] = {{{-1, -1, 0.5f}, {0, 0, 1}, {0, 0}, {0, 0}},
                                     {{1, -1, 0.5f}, {0, 0, 1}, {1, 0}, {1, 0}},
                                     {{1, 1, 0.5f}, {0, 0, 1}, {1, 1}, {1, 1}},
                                     {{-1, 1, 0.5f}, {0, 0, 1}, {0, 1}, {0, 1}}};
const uint32_t kIndices[] = {0, 1, 2, 0, 2, 3};
const MoTechLightSurface kOpaque{kRoom, 0, kTexture, MOTECH_SURFACE_DEFAULT,
                                 4,     6, kSquare,  kIndices};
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

/** A light from +z that gives a facing surface `level` of irradiance. */
MoTechLight sun(float level) {
    MoTechLight light{};
    light.type = MOTECH_LIGHT_DIRECTIONAL;
    light.direction = {0, 0, -1};
    light.color = {1, 1, 1};
    light.intensity = level;
    return light;
}

std::string scene_bytes(const MoTechLightSurface &surface,
                        std::span<const MoTechLightSceneLight> lights) {
    const MoTechLightScene scene{&surface, lights.data(), 1, static_cast<uint32_t>(lights.size())};
    size_t size = 0;
    CHECK(motech_light_scene_write(&scene, MOTECH_LIGHT_FILE_BINARY, nullptr, 0, &size) ==
          MOTECH_OK);
    std::string out(size, '\0');
    CHECK(motech_light_scene_write(&scene, MOTECH_LIGHT_FILE_BINARY,
                                   reinterpret_cast<uint8_t *>(out.data()), size,
                                   &size) == MOTECH_OK);
    return out;
}

/** What the lightmap holds: two colors, no light, or white light on the left half and a shadow on
 * the right. */
enum class Bake : uint8_t { Colors, Dark, HalfShade };

/** A 4 by 2 RGBM8 atlas at range 2: blue on the left, and on the right the rectangle of the
 *  square, which holds 0.5 red and 0.25 green. */
std::string bake_bytes(const MoTechLightSurface &surface,
                       std::span<const MoTechLightSceneLight> lights, Bake kind) {
    static const uint8_t texels[] = {0,   0,   255, 255, 0,  0,  255, 255, 255, 128, 0,
                                     64,  255, 128, 0,   64, 0,  0,   255, 255, 0,   0,
                                     255, 255, 255, 128, 0,  64, 255, 128, 0,   64};
    static const uint8_t black[sizeof(texels)] = {};
    static const uint8_t half[] = {0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 128, 0, 0, 0, 0,
                                   0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 128, 0, 0, 0, 0};
    static_assert(sizeof half == sizeof texels);
    const uint8_t *const held = kind == Bake::Colors ? texels : kind == Bake::Dark ? black : half;
    const MoTechLightImage image{MOTECH_LIGHT_ENCODING_RGBM8, 4, 2, sizeof(texels), 2, held};
    const MoTechLightBinding binding{kRoom, 0, 0, 2,
                                     0,     2, 2, motech_light_surface_layout(&surface)};
    const MoTechLightScene scene{&surface, lights.data(), 1, static_cast<uint32_t>(lights.size())};
    const MoTechLightBake bake{&image, &binding, 1, 1, motech_light_scene_light_signature(&scene)};
    size_t size = 0;
    CHECK(motech_light_bake_write(&bake, MOTECH_LIGHT_FILE_BINARY, nullptr, 0, &size) == MOTECH_OK);
    std::string out(size, '\0');
    CHECK(motech_light_bake_write(&bake, MOTECH_LIGHT_FILE_BINARY,
                                  reinterpret_cast<uint8_t *>(out.data()), size,
                                  &size) == MOTECH_OK);
    return out;
}

/** An albedo file of one texel of one color and alpha under a material number. */
std::string albedo_bytes(std::array<uint8_t, 4> color, uint32_t material = kTexture) {
    const df::level::AlbedoTexture texture{
        material, 0, 1, 1, {color[0], color[1], color[2], color[3]}};
    const auto bytes = df::level::encode_albedo({&texture, 1});
    return {bytes.begin(), bytes.end()};
}

using Colors = std::vector<df::level::Painted>;

/** One color on every corner of the square. */
Colors evenly(float r, float g, float b, float alpha = 1) {
    return Colors(std::size(kSquare), {{r, g, b}, alpha});
}

/** A painted light file. */
std::string painted_bytes(std::span<const df::level::Painted> colors) {
    const auto bytes = df::level::encode_painted_light(colors);
    return {bytes.begin(), bytes.end()};
}

using Files = std::map<std::string, std::string>;

LightFiles reader(const Files &files) {
    return [&files](const std::string &name) -> std::optional<std::string> {
        const auto at = files.find(name);
        return at == files.end() ? std::nullopt : std::optional(at->second);
    };
}

struct Made {
    const MoTechLightSurface &surface = kOpaque;
    std::span<const MoTechLightSceneLight> lights{};
    std::array<uint8_t, 4> color{255, 255, 255, 255};
    Colors painted = evenly(1, 1, 1);
    bool baked = true;
    Bake bake = Bake::Colors;
};

Files files_of(const Made &made) {
    Files files{{df::level::kLightingStampFile, std::string(df::level::kLightingStamp)},
                {"levels/level7.light_scene.bin", scene_bytes(made.surface, made.lights)},
                {"levels/level7.albedo.bin", albedo_bytes(made.color)},
                {"levels/level7.painted_light.bin", painted_bytes(made.painted)}};
    if (made.baked) {
        files["levels/level7.light_bake.bin"] = bake_bytes(made.surface, made.lights, made.bake);
    }
    return files;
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
               {{kRoom, {0.5f, 0.5f, 0.5f}}}) == 2);
    CHECK(middle_is(192, 128, 64));
    // A room that the guest animates no light of keeps the full color.
    CHECK(show({.lights = live, .painted = with_live}, kBaked.mode) == 2);
    CHECK(middle_is(255, 192, 128));
}

/** A night wall that its lights would brighten stays as dark as it was painted, and without the
 * tint of those lights. */
void a_night_wall_stays_dark() {
    const MoTechLightSceneLight lights[] = {{sun(0.5f), 0}, {sun(0.5f), kRoom}};
    const auto night = evenly(0.25f, 0.25f, 0.25f);
    CHECK(show({.lights = lights, .painted = night}, kBaked.mode) == 2);
    CHECK(middle_is(64, 64, 64));
    CHECK(show({.lights = lights, .painted = night, .baked = false}, kDynamic.mode) == 1);
    CHECK(middle_is(64, 64, 64));
    // The live light is dimmed alike, and still follows the animated color of its room.
    CHECK(show({.lights = lights, .painted = night, .baked = false}, kDynamic.mode, kOpaquePass,
               {{kRoom, {0.5f, 0.5f, 0.5f}}}) == 1);
    CHECK(middle_is(32, 32, 32));
    CHECK(show({.painted = evenly(0, 0, 0)}, kBaked.mode) == 2);
    CHECK(middle_is(0, 0, 0));
}

/** A shadow painted over one side of a surface fades to its lit side in both modes. */
void a_painted_shadow_keeps_its_corners() {
    const Colors shadow{{{0, 0, 0}}, {{1, 1, 1}}, {{1, 1, 1}}, {{0, 0, 0}}};
    CHECK(show({.painted = shadow, .baked = false}, kDynamic.mode) == 1);
    CHECK(middle_is(129, 129, 129));
    CHECK(show({.painted = shadow, .bake = Bake::Dark}, kBaked.mode) == 2);
    CHECK(middle_is(129, 129, 129));
}

/** The red of the target in the middle row. */
int red_at(int x) {
    const auto pixels = gs_gpu_vram_needed(0, 0, 1, {x, kHigh / 2, 1, 1});
    return pixels.empty() ? -1 : static_cast<int>(pixels[0] & 255);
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
    const sys::Rect middle{kWide / 2, kHigh / 2, 1, 1};
    // The first read of a depth buffer only makes its view, so the room is drawn once more.
    (void)gs_gpu_depth_needed(kZ16, kDepthBase, 1, middle);
    gs_gpu_native_draw(next_draw_id() - 1, target(), {});
    const auto depth = gs_gpu_depth_needed(kZ16, kDepthBase, 1, middle);
    CHECK(depth.size() == 1 && std::abs(int(depth[0]) - 32767) <= 2);
}

/** Two draws that differ only in their lightmap are not one device call. */
void lightmaps_keep_draws_apart() {
    MoTechGpuPipeline a{};
    a.lightmapped = 1;
    a.lightmap.texture = 1;
    MoTechGpuPipeline b = a;
    CHECK(sys::gpu_same_pipeline(a, b));
    b.lightmap.texture = 2;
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
    CHECK(!path.take(kAuthentic, kLevel, reader(files), why) && why.empty());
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
    CHECK(!path.take(kAuthentic, kLevel, reader(files), why) && why.empty());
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
    CHECK(world.meshes.empty());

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
    MeshDraw short_colors;
    const Vertex corners[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    short_colors.mesh = register_mesh(corners);
    short_colors.material = register_material({});
    short_colors.colors.resize(2);
    CHECK(submit_mesh(short_colors) == 0 && submit_meshes({short_colors}) == 0);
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
    a_painted_shadow_keeps_its_corners();
    a_half_shaded_surface_is_not_washed_out();
    dynamic_draws_the_painted_light();
    overlapping_surfaces_add_their_light_once();
    glass_blends_in_its_own_pass();
    painted_alpha_thins_a_blended_surface();
    depth_is_that_of_the_guest();
    lightmaps_keep_draws_apart();
    the_path_takes_a_level_it_can_draw();
    refusals();
    gs_gpu_reset();
    sys::set_gpu_enqueue_hook(nullptr);
    return test_finish();
}
