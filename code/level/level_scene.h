// SPDX-License-Identifier: GPL-3.0-or-later
// Turns one level background file of the disc (bg/levelN/levelN.raw) into the static surfaces and
// lights of a MoTech light scene, with the albedo coordinate uv1 of the disc and a lightmap
// coordinate uv2 of its own. The record layouts are those of the TimeSplitters decompilation:
// BgRoom, ObModel, ObPart, ObGeometry, ObVifChunk and Light.
//
// Torches and flares are not here. The game queues them anew every frame, so no level file holds
// them. Props placed by the level setup are not decoded, so neither are their lights.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <vector>

extern "C" {
#include "motech/light_scene.h"
}

namespace df::level {

/** A level file or a record of it that is refused. Nothing of the level is kept. */
struct Refused : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/** The material of a surface that has no texture. */
inline constexpr uint32_t kNoMaterial = UINT32_MAX;
/** The material of an environment mapped surface, a chunk of format 2. The disc holds its normals
 *  where other chunks hold texture coordinates, and the game works those out from each view. So it
 *  casts shadows in a bake, and the game draws it in every lighting mode. */
inline constexpr uint32_t kReflectionMaterial = UINT32_MAX - 1;

/** The most background lights the game keeps for a level. It drops the rest. */
inline constexpr uint32_t kMaxLevelLights = 300;

/**
 * One flat surface of a room: connected triangles of one plane, material and pass that do not
 * overlap, so uv2 maps each point of the surface to one place. material is the texture number of
 * the disc. uv1 counts in widths and heights of that texture padded to powers of two, so 1.0 is one
 * repeat. Corners of one place that differ in uv1 are separate vertices.
 */
struct Surface {
    uint32_t room = 0;
    uint32_t surface = 0;
    uint32_t material = kNoMaterial;
    uint32_t flags = 0;
    std::vector<MoTechLightVertex> vertices;
    std::vector<uint32_t> indices;
    /** The vertex color that Authentic draws, one for each vertex, 1.0 showing a texture as it is.
     */
    std::vector<MoTechVec3> colors;
    /** The alpha of that color, one for each vertex: how much of what lies under a surface of the
     *  blended pass the vertex covers, 1.0 being all of it. */
    std::vector<float> alphas;
};

/** The vertex color of one vertex as the painted light keeps it. */
struct Painted {
    MoTechVec3 color;
    float alpha = 1.0f;
};

/** The static surfaces and the lights of a level, in the order of a MoTech light scene. */
struct Scene {
    std::vector<Surface> surfaces;
    std::vector<MoTechLightSceneLight> lights;
    /** The SamplerFlag bits of every material that a surface names. */
    std::map<uint32_t, uint32_t> materials;
    uint32_t dropped_lights = 0;
};

/**
 * Decodes a level file. live_rooms are the rooms whose light the game animates with roomlightSet.
 * The lights of such a room take its number as their group and stay out of the static bake. All
 * other lights take group 0. The intensity of each light and the sun, which is the last light, come
 * from the vertex colors, as level_light.h tells. Throws Refused for any record that does not hold.
 */
Scene decode(std::span<const uint8_t> file, const std::set<uint32_t> &live_rooms);

/** The surfaces as MoTech takes them. They borrow the scene. */
std::vector<MoTechLightSurface> surfaces_of(const Scene &scene);

/** The bytes of the scene in a file form of MoTech. Throws Refused when it does not fit one. */
std::vector<uint8_t> encode(const Scene &scene, MoTechLightFileFormat format);

} // namespace df::level
