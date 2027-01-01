// SPDX-License-Identifier: GPL-3.0-or-later
/** The seam between the Lighting option and a renderer. Authentic is the PS2 vertex lighting, which
 *  reads the light painted on the vertices and the albedo textures of a level where it has them.
 *  Baked and Dynamic read the light scene of the level: that, its lightmap, the lights that stay
 *  live and the shadows they cast. r_rooms.h draws the rooms of a level in world space in place of
 *  the guest, through the room hooks of g_public.h. */
#pragma once
#include "level/level_scene.h"
#include "level/level_texture.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

extern "C" {
#include <motech/light_scene.h>
#include <motech/shadow.h>
}

namespace dfs::renderer {
/** Reads a file of the data folder by its name there, or nothing when it cannot. */
using LightFiles = std::function<std::optional<std::string>(const std::string &name)>;

/** The values of the Lighting and Shadows options. */
struct LightChoice {
    int mode;
    bool shadows;
};

/** The light scene of one level, its bake and its textures. A file the data folder lacks leaves its
 *  part null or empty. */
struct LightLevel {
    std::unique_ptr<MoTechLightScene, decltype(&motech_light_scene_free)> scene{
        nullptr, motech_light_scene_free};
    std::unique_ptr<MoTechLightBake, decltype(&motech_light_bake_free)> bake{
        nullptr, motech_light_bake_free};
    std::vector<df::level::AlbedoTexture> albedo;
    /** The vertex colors of Authentic, in the order of the vertices of the scene. */
    std::vector<df::level::Painted> painted;
};

/** Reads levels/levelN.light_scene.bin, levels/levelN.light_bake.bin, levels/levelN.albedo.bin
 *  and levels/levelN.painted_light.bin into an empty level.
 *  Returns why a file that is there cannot be used, empty when done: another version of the game
 *  wrote it, it is broken, the bake was made for another scene or its format cannot be sampled. A
 * refused level stays empty. */
std::string load_light_level(uint32_t number, const LightFiles &files, LightLevel &out);

/** Says what the level lacks for a choice other than Authentic, empty when it has all of it. */
std::string missing_lighting(const LightLevel &level, const LightChoice &choice);

/** Says why the choice cannot replace the previous one, empty when it can. Authentic is always
 *  given back. A networked match keeps the GS path, since the draw lists live in guest memory that
 *  every machine must hold alike. With a level in play that level must have the data of the choice,
 *  and with none, as in the main menu and at boot, one level of the data folder must. */
std::string lighting_refusal(const LightChoice &next, const LightChoice &previous,
                             std::optional<uint32_t> level, const LightFiles &files,
                             bool networked);

/** Tells whether a light of a scene is lit live under a choice other than Authentic. */
bool light_is_live(const MoTechLightSceneLight &entry, const LightChoice &choice);

/** The linear irradiance of one texel of an RGBM8 or RGBA16F image. */
MoTechVec3 lightmap_texel(const MoTechLightImage &image, uint32_t x, uint32_t y);

/** The linear irradiance of the lightmap of a surface at its uv2, filtered over the four nearest
 *  texels of the surface. Nothing without a bake that binds the surface. */
std::optional<MoTechVec3> sample_lightmap(const LightLevel &level, uint32_t room, uint32_t surface,
                                          const float (&uv2)[2]);

/** The channels of a painted color: red, green, blue and alpha. */
inline constexpr size_t kPaintedChannels = 4;

/** What the animated light of a room multiplies the colors of its lights by in this frame. */
struct RoomScale {
    uint32_t room;
    MoTechVec3 scale;
    /** What the game multiplies the painted colors of the room by, above the least light that it
     *  leaves them: red, green, blue and alpha. All 1 is a room that it does not tint. */
    std::array<float, kPaintedChannels> painted{1, 1, 1, 1};
};

/** What changes from frame to frame. */
struct LightFrameInput {
    std::span<const RoomScale> rooms;            /**< One for every live room of the level. */
    std::span<const MoTechLight> effects;        /**< Weapon flashes and other passing lights. */
    std::span<const MoTechShadowCaster> casters; /**< The bodies that cast shadows. */
    std::span<const MoTechVec3> eyes;            /**< The eye of every view. */
    MoTechShadowBudget budget;                   /**< What the shadows may cost. */
};

/** The lighting of one frame. */
struct LightFrame {
    uint32_t toggles = 0;            /**< MoTechLightingToggle bits. */
    std::vector<MoTechLight> lights; /**< The lights that are lit live. */
    MoTechShadowPlan plan{};         /**< The shadow tiles, whose lights index into lights. */
};

/** Fills the lighting of a frame: nothing but the toggles for Authentic, else the live lights of
 *  the level in their room colors, the effect lights and, with Shadows on, the shadow plan. Returns
 *  why it cannot, empty when done, and leaves out alone then. */
std::string compose_lighting(const LightLevel &level, const LightChoice &choice,
                             const LightFrameInput &input, LightFrame &out);
} // namespace dfs::renderer
