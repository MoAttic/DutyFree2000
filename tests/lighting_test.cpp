// SPDX-License-Identifier: GPL-3.0-or-later
// The lighting seam: Authentic is kept, Baked and Dynamic are refused without their data, lightmaps
// are sampled, room lights stay live and shadows switch. Scenes and bakes are made up in memory.
#include "dfs_check.h"
#include "level/level_light.h"
#include "renderer/r_lighting.h"
#include <cmath>
#include <map>

using namespace dfs;

namespace {
using renderer::compose_lighting;
using renderer::LightChoice;
using renderer::LightFrame;
using renderer::LightFrameInput;
using renderer::lighting_refusal;
using renderer::LightLevel;

constexpr uint32_t kLevel = 7, kLiveRoom = 3;
constexpr LightChoice kAuthentic{MOTECH_LIGHT_BACKEND_AUTHENTIC, false};
constexpr LightChoice kBaked{MOTECH_LIGHT_BACKEND_BAKED, false};
constexpr LightChoice kDynamic{MOTECH_LIGHT_BACKEND_TRACED, false};

using Files = std::map<std::string, std::string>;

renderer::LightFiles reader(const Files &files) {
    return [&files](const std::string &name) -> std::optional<std::string> {
        const auto at = files.find(name);
        return at == files.end() ? std::nullopt : std::optional(at->second);
    };
}

/** A lamp above the floor, white and of one intensity. */
MoTechLight lamp() {
    MoTechLight light{};
    light.type = MOTECH_LIGHT_POINT;
    light.position = {0, 4, 0};
    light.color = {1, 1, 1};
    light.intensity = 1;
    light.attenuation = {1, 0, 0, 20};
    return light;
}

const MoTechLightVertex kFloor[] = {{{0, 0, 0}, {0, 1, 0}, {0, 0}, {0, 0}},
                                    {{1, 0, 0}, {0, 1, 0}, {0, 0}, {1, 0}},
                                    {{0, 0, 1}, {0, 1, 0}, {0, 0}, {0, 1}}};
const uint32_t kTriangle[] = {0, 1, 2};
const MoTechLightSurface kSurface{1, 0, 0, MOTECH_SURFACE_DEFAULT, 3, 3, kFloor, kTriangle};

/** A scene of one floor with a static lamp and the lamp of a live room, both of `first`. */
std::string scene_bytes(const MoTechLight &first = lamp()) {
    const MoTechLightSceneLight lights[] = {{first, 0}, {first, kLiveRoom}};
    const MoTechLightScene scene{&kSurface, lights, 1, 2};
    size_t size = 0;
    CHECK(motech_light_scene_write(&scene, MOTECH_LIGHT_FILE_BINARY, nullptr, 0, &size) ==
          MOTECH_OK);
    std::string out(size, '\0');
    CHECK(motech_light_scene_write(&scene, MOTECH_LIGHT_FILE_BINARY,
                                   reinterpret_cast<uint8_t *>(out.data()), size,
                                   &size) == MOTECH_OK);
    return out;
}

/** A 2 by 2 RGBM8 bake of the floor: red, green on top, blue, white below, at range 2. */
std::string bake_bytes(uint64_t layout = motech_light_surface_layout(&kSurface),
                       const MoTechLight &first = lamp()) {
    static const uint8_t texels[] = {255, 0, 0,   255, 0,   255, 0,   255,
                                     0,   0, 255, 255, 255, 255, 255, 255};
    const MoTechLightImage image{MOTECH_LIGHT_ENCODING_RGBM8, 2, 2, sizeof(texels), 2, texels};
    const MoTechLightBinding binding{1, 0, 0, 0, 0, 2, 2, layout};
    const MoTechLightSceneLight lights[] = {{first, 0}, {first, kLiveRoom}};
    const MoTechLightScene scene{&kSurface, lights, 1, 2};
    const MoTechLightBake bake{&image, &binding, 1, 1, motech_light_scene_light_signature(&scene)};
    size_t size = 0;
    CHECK(motech_light_bake_write(&bake, MOTECH_LIGHT_FILE_BINARY, nullptr, 0, &size) == MOTECH_OK);
    std::string out(size, '\0');
    CHECK(motech_light_bake_write(&bake, MOTECH_LIGHT_FILE_BINARY,
                                  reinterpret_cast<uint8_t *>(out.data()), size,
                                  &size) == MOTECH_OK);
    return out;
}

std::string albedo_bytes() {
    const df::level::AlbedoTexture white{0, 0, 1, 1, {255, 255, 255, 255}};
    const auto bytes = df::level::encode_albedo({&white, 1});
    return {bytes.begin(), bytes.end()};
}

std::string painted_bytes() {
    const std::vector<df::level::Painted> colors(std::size(kFloor), {{0.5f, 0.5f, 0.5f}});
    const auto bytes = df::level::encode_painted_light(colors);
    return {bytes.begin(), bytes.end()};
}

Files lit_files() {
    return {{df::level::kLightingStampFile, std::string(df::level::kLightingStamp)},
            {"levels/level7.light_scene.bin", scene_bytes()},
            {"levels/level7.painted_light.bin", painted_bytes()},
            {"levels/level7.light_bake.bin", bake_bytes()},
            {"levels/level7.albedo.bin", albedo_bytes()}};
}

std::string refusal(const LightChoice &next, const Files &files, bool networked = false,
                    const LightChoice &previous = kAuthentic) {
    return lighting_refusal(next, previous, kLevel, reader(files), networked);
}

/** Authentic always comes back, and composes no light of its own. */
void authentic_fallback() {
    CHECK(refusal(kAuthentic, {}, true, kBaked).empty());
    CHECK(refusal({kAuthentic.mode, true}, {}, true, {kBaked.mode, true}).empty());
    CHECK(refusal({kAuthentic.mode, true}, {}) == "Shadows need Baked or Dynamic lighting");
    LightFrame frame;
    CHECK(compose_lighting(LightLevel{}, {kAuthentic.mode, true}, {}, frame).empty());
    CHECK(frame.toggles == MOTECH_LIGHTING_BAKED && frame.lights.empty() &&
          frame.plan.tile_count == 0);
    CHECK(compose_lighting(LightLevel{}, {9, false}, {}, frame) == "Unknown lighting mode");
}

/** A level without its data is refused, and so are a networked match and shadows. */
void missing_data_is_refused() {
    CHECK(refusal(kBaked, {}) == "No baked lighting for this level yet");
    CHECK(refusal(kDynamic, {}) == "No lighting data for this level");
    Files scene_only{{df::level::kLightingStampFile, std::string(df::level::kLightingStamp)},
                     {"levels/level7.light_scene.bin", scene_bytes()}};
    CHECK(refusal(kBaked, scene_only) == "No baked lighting for this level yet");
    // An export without the light painted on its vertices lacks lighting data.
    CHECK(refusal(kDynamic, scene_only) == "No lighting data for this level");
    scene_only["levels/level7.painted_light.bin"] = "no painted light";
    CHECK(refusal(kDynamic, scene_only) == "The lighting data of this level is broken");
    scene_only["levels/level7.painted_light.bin"] = painted_bytes();
    CHECK(refusal(kDynamic, scene_only) == "No textures for this level yet");
    scene_only["levels/level7.albedo.bin"] = albedo_bytes();
    CHECK(refusal(kDynamic, scene_only).empty());
    CHECK(refusal(kBaked, lit_files()).empty());
    CHECK(refusal({kBaked.mode, true}, lit_files()) == "Character shadows are not drawn yet");
    CHECK(refusal(kBaked, lit_files(), true) == "A networked match draws Authentic lighting");
    Files broken = lit_files();
    broken["levels/level7.albedo.bin"] = "no textures";
    CHECK(refusal(kBaked, broken) == "The textures of this level are broken");
    broken["levels/level7.light_bake.bin"] = "no bake";
    CHECK(refusal(kBaked, broken) == "The baked lighting of this level is broken");
    broken["levels/level7.light_bake.bin"] = bake_bytes(1);
    CHECK(refusal(kBaked, broken) == "The baked lighting does not match this level");
    broken["levels/level7.light_scene.bin"] = "no scene";
    CHECK(refusal(kDynamic, broken) == "The lighting data of this level is broken");
    LightLevel level;
    CHECK(!renderer::load_light_level(kLevel, reader(broken), level).empty());
    CHECK(!level.scene && !level.bake && level.albedo.empty());
}

/** Data that another version of the game wrote is refused as a whole, its bake included. */
void older_data_is_refused() {
    const std::string why = "The lighting data is from another version of the game";
    Files older = lit_files();
    older[df::level::kLightingStampFile] = "2\n";
    CHECK(refusal(kBaked, older) == why && refusal(kDynamic, older) == why);
    older.erase(df::level::kLightingStampFile);
    CHECK(refusal(kBaked, older) == why && refusal(kDynamic, older) == why);
    CHECK(refusal(kAuthentic, older, false, kBaked).empty());
}

/** A bake of other lights is refused although every surface matches, as a copy made by hand is. */
void bake_of_other_lights_is_refused() {
    const std::string why = "The baked lighting does not match this level";
    MoTechLight moved = lamp();
    moved.position.x = 1;
    Files copied = lit_files();
    copied["levels/level7.light_bake.bin"] =
        bake_bytes(motech_light_surface_layout(&kSurface), moved);
    CHECK(refusal(kBaked, copied) == why);
    LightLevel level;
    CHECK(renderer::load_light_level(kLevel, reader(copied), level) == why);
    CHECK(!level.scene && !level.bake);
    copied["levels/level7.light_scene.bin"] = scene_bytes(moved);
    CHECK(refusal(kBaked, copied).empty());
}

/** The refusal with no level in play, as in the main menu and at boot. */
std::string menu_refusal(const LightChoice &next, const Files &files) {
    return lighting_refusal(next, kAuthentic, std::nullopt, reader(files), false);
}

/** With no level in play one level of the folder must have what the choice needs. */
void menu_asks_the_folder() {
    CHECK(menu_refusal(kBaked, {}) == "No level has baked lighting yet");
    CHECK(menu_refusal(kDynamic, {}) == "No level has lighting data yet");
    CHECK(menu_refusal(kBaked, lit_files()).empty());
    CHECK(menu_refusal(kDynamic, lit_files()).empty());
    CHECK(menu_refusal({kBaked.mode, true}, lit_files()) == "Character shadows are not drawn yet");
    Files unbaked = lit_files();
    unbaked.erase("levels/level7.light_bake.bin");
    CHECK(menu_refusal(kBaked, unbaked) == "No level has baked lighting yet");
    CHECK(menu_refusal(kDynamic, unbaked).empty());
    Files broken = lit_files();
    broken["levels/level7.light_bake.bin"] = "no bake";
    CHECK(menu_refusal(kBaked, broken) == "The baked lighting of this level is broken");
    // A good level makes up for a broken one before it.
    broken["levels/level9.light_scene.bin"] = scene_bytes();
    broken["levels/level9.light_bake.bin"] = bake_bytes();
    broken["levels/level9.albedo.bin"] = albedo_bytes();
    broken["levels/level9.painted_light.bin"] = painted_bytes();
    CHECK(menu_refusal(kBaked, broken).empty());
}

bool near(MoTechVec3 a, MoTechVec3 b) {
    return std::fabs(a.x - b.x) < 0.01f && std::fabs(a.y - b.y) < 0.01f &&
           std::fabs(a.z - b.z) < 0.01f;
}

LightLevel lit_level() {
    const Files files = lit_files();
    LightLevel level;
    CHECK(renderer::load_light_level(kLevel, reader(files), level).empty());
    CHECK(level.scene && level.bake);
    return level;
}

/** Texel centers give their texel, the middle blends all four and the edges do not bleed. */
void lightmap_is_sampled() {
    const LightLevel level = lit_level();
    const auto at = [&level](float u, float v) {
        const float uv[2] = {u, v};
        const auto color = renderer::sample_lightmap(level, 1, 0, uv);
        CHECK(color.has_value());
        return color.value_or(MoTechVec3{});
    };
    CHECK(near(at(0.25f, 0.25f), {2, 0, 0}));
    CHECK(near(at(0.75f, 0.25f), {0, 2, 0}));
    CHECK(near(at(0, 1), {0, 0, 2}));
    CHECK(near(at(0.5f, 0.5f), {1, 1, 1}));
    const float uv[2] = {0, 0};
    CHECK(!renderer::sample_lightmap(level, 2, 0, uv));
    CHECK(!renderer::sample_lightmap(LightLevel{}, 1, 0, uv));
}

/** Baked keeps the room and effect lights live in the room's color; Dynamic lights everything. */
void room_lights_compose() {
    const LightLevel level = lit_level();
    const renderer::RoomScale rooms[] = {{kLiveRoom, {0.5f, 0.25f, 0}}};
    MoTechLight flash = lamp();
    flash.flags = MOTECH_LIGHT_EFFECT;
    LightFrameInput input;
    input.rooms = rooms;
    input.effects = {&flash, 1};
    LightFrame frame;
    CHECK(compose_lighting(level, kBaked, input, frame).empty());
    CHECK(frame.lights.size() == 2 && near(frame.lights[0].color, {0.5f, 0.25f, 0}));
    CHECK(frame.lights[1].flags == MOTECH_LIGHT_EFFECT);
    CHECK((frame.toggles & MOTECH_LIGHTING_BAKED) != 0);
    CHECK(compose_lighting(level, kDynamic, input, frame).empty());
    CHECK(frame.lights.size() == 3 && near(frame.lights[0].color, {1, 1, 1}));
    CHECK((frame.toggles & MOTECH_LIGHTING_BAKED) == 0);
    CHECK(compose_lighting(level, kBaked, {}, frame) == "No color for the light of room 3");
    CHECK(frame.lights.size() == 3);
    CHECK(compose_lighting(LightLevel{}, kBaked, input, frame) ==
          "No baked lighting for this level yet");
}

/** Shadows on plans a tile for each live light and body, off plans none. */
void shadows_switch() {
    const LightLevel level = lit_level();
    const renderer::RoomScale rooms[] = {{kLiveRoom, {1, 1, 1}}};
    const MoTechShadowCaster body{{1, 1, 1}, 0.5f, 1, {0, 0, 0}};
    const MoTechVec3 eye{3, 2, 3};
    LightFrameInput input;
    input.rooms = rooms;
    input.casters = {&body, 1};
    input.eyes = {&eye, 1};
    input.budget = {512, 256, 64, 4, 2, 10};
    LightFrame frame;
    CHECK(compose_lighting(level, {kBaked.mode, true}, input, frame).empty());
    CHECK(frame.plan.tile_count == 1 && (frame.toggles & MOTECH_LIGHTING_SHADOWS) != 0);
    CHECK(compose_lighting(level, kBaked, input, frame).empty());
    CHECK(frame.plan.tile_count == 0 && (frame.toggles & MOTECH_LIGHTING_SHADOWS) == 0);
    input.eyes = {};
    CHECK(compose_lighting(level, {kBaked.mode, true}, input, frame) ==
          "The shadows of this frame were refused");
}
} // namespace

/** Runs every case inside the budget. */
int main() {
    test_begin();
    authentic_fallback();
    missing_data_is_refused();
    older_data_is_refused();
    bake_of_other_lights_is_refused();
    menu_asks_the_folder();
    lightmap_is_sampled();
    room_lights_compose();
    shadows_switch();
    return test_finish();
}
