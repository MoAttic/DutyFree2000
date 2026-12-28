// SPDX-License-Identifier: GPL-3.0-or-later
/** The seam between the Lighting option and a renderer. Authentic is the PS2 vertex lighting of the
 *  GS path and needs nothing here. Baked and Dynamic read the light scene of the level: its
 *  lightmap, the lights that stay live and the shadows they cast. The GS path gets screen space
 *  vertices only. r_rooms.h draws the rooms of a level in world space, and the room hooks of
 *  g_public.h can give it the camera and the visible rooms of the guest and keep the guest from
 *  drawing its own. Nothing joins the two: no draw shows a surface's own texture under its light,
 *  so both are still refused. */
#pragma once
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
/** Whether the GS path can put Baked or Dynamic light on screen. */
inline constexpr bool kGsDrawsLighting = false;

/** Reads a file of the data folder by its name there, or nothing when it cannot. */
using LightFiles = std::function<std::optional<std::string>(const std::string &name)>;

/** The values of the Lighting and Shadows options. */
struct LightChoice {
    int mode;
    bool shadows;
};

/** The light scene of one level and its bake. A file the data folder lacks leaves its part null. */
struct LightLevel {
    std::unique_ptr<MoTechLightScene, decltype(&motech_light_scene_free)> scene{
        nullptr, motech_light_scene_free};
    std::unique_ptr<MoTechLightBake, decltype(&motech_light_bake_free)> bake{
        nullptr, motech_light_bake_free};
};

/** Reads levels/levelN.light_scene.bin and levels/levelN.light_bake.bin into an empty level.
 *  Returns why a file that is there cannot be used, empty when done: it is broken, the bake was
 *  made for another scene or its format cannot be sampled. A refused level stays empty. */
std::string load_light_level(uint32_t number, const LightFiles &files, LightLevel &out);

/** Says why the choice cannot replace the previous one for a level, empty when it can. Authentic
 *  is always given back. draws says whether the renderer can show Baked and Dynamic light. */
std::string lighting_refusal(const LightChoice &next, const LightChoice &previous, uint32_t level,
                             const LightFiles &files, bool draws);

/** The linear irradiance of one texel of an RGBM8 or RGBA16F image. */
MoTechVec3 lightmap_texel(const MoTechLightImage &image, uint32_t x, uint32_t y);

/** The linear irradiance of the lightmap of a surface at its uv2, filtered over the four nearest
 *  texels of the surface. Nothing without a bake that binds the surface. */
std::optional<MoTechVec3> sample_lightmap(const LightLevel &level, uint32_t room, uint32_t surface,
                                          const float (&uv2)[2]);

/** What the animated light of a room multiplies the colors of its lights by in this frame. */
struct RoomScale {
    uint32_t room;
    MoTechVec3 scale;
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
