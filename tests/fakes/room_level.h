// SPDX-License-Identifier: GPL-3.0-or-later
// A made up lit level held in memory: the light scene, bake, albedo and painted light files of one
// room, for the tests of the world space room path.
#pragma once
#include "../dfs_check.h"
#include "level/level_light.h"
#include "renderer/r_rooms.h"
#include <map>

namespace dfs::test::room {
using namespace dfs::renderer;

constexpr uint32_t kLevel = 7, kRoom = 3, kTexture = 5;

/** A square over the whole view at half the clip depth, facing +z, with uv2 across its own
 *  lightmap. */
inline const MoTechLightVertex kSquare[] = {{{-1, -1, 0.5f}, {0, 0, 1}, {0, 0}, {0, 0}},
                                            {{1, -1, 0.5f}, {0, 0, 1}, {1, 0}, {1, 0}},
                                            {{1, 1, 0.5f}, {0, 0, 1}, {1, 1}, {1, 1}},
                                            {{-1, 1, 0.5f}, {0, 0, 1}, {0, 1}, {0, 1}}};
inline const uint32_t kIndices[] = {0, 1, 2, 0, 2, 3};
inline const MoTechLightSurface kOpaque{kRoom, 0, kTexture, MOTECH_SURFACE_DEFAULT,
                                        4,     6, kSquare,  kIndices};

/** A light from +z that gives a facing surface `level` of irradiance. */
inline MoTechLight sun(float level) {
    MoTechLight light{};
    light.type = MOTECH_LIGHT_DIRECTIONAL;
    light.direction = {0, 0, -1};
    light.color = {1, 1, 1};
    light.intensity = level;
    return light;
}

inline std::string scene_bytes(const MoTechLightSurface &surface,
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
inline std::string bake_bytes(const MoTechLightSurface &surface,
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
inline std::string albedo_bytes(std::array<uint8_t, 4> color, uint32_t material = kTexture) {
    const df::level::AlbedoTexture texture{
        material, 0, 1, 1, {color[0], color[1], color[2], color[3]}};
    const auto bytes = df::level::encode_albedo({&texture, 1});
    return {bytes.begin(), bytes.end()};
}

using Colors = std::vector<df::level::Painted>;

/** One color on every corner of the square. */
inline Colors evenly(float r, float g, float b, float alpha = 1) {
    return Colors(std::size(kSquare), {{r, g, b}, alpha});
}

/** A painted light file. */
inline std::string painted_bytes(std::span<const df::level::Painted> colors) {
    const auto bytes = df::level::encode_painted_light(colors);
    return {bytes.begin(), bytes.end()};
}

using Files = std::map<std::string, std::string>;

struct Made {
    const MoTechLightSurface &surface = kOpaque;
    std::span<const MoTechLightSceneLight> lights{};
    std::array<uint8_t, 4> color{255, 255, 255, 255};
    Colors painted = evenly(1, 1, 1);
    bool baked = true;
    Bake bake = Bake::Colors;
};

/** The files of level kLevel by their names in the data folder. */
inline Files files_of(const Made &made) {
    Files files{{df::level::kLightingStampFile, std::string(df::level::kLightingStamp)},
                {"levels/level7.light_scene.bin", scene_bytes(made.surface, made.lights)},
                {"levels/level7.albedo.bin", albedo_bytes(made.color)},
                {"levels/level7.painted_light.bin", painted_bytes(made.painted)}};
    if (made.baked) {
        files["levels/level7.light_bake.bin"] = bake_bytes(made.surface, made.lights, made.bake);
    }
    return files;
}
} // namespace dfs::test::room
