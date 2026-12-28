// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_rooms.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace dfs::renderer {
namespace {
constexpr float kByteMax = 255.0f;
constexpr uint32_t kGreenShift = 8, kBlueShift = 16;
constexpr uint32_t kOpaqueAlpha = 0xff000000u;

/** The byte of a linear value, cut at what a target holds. */
uint32_t byte_of(float value) {
    return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * kByteMax));
}

/** Registers one lightmap image as a texture of its irradiance. */
TextureHandle register_lightmap(const MoTechLightImage &image) {
    std::vector<uint32_t> texels;
    texels.reserve(size_t{image.width} * image.height);
    for (uint32_t y = 0; y < image.height; ++y) {
        for (uint32_t x = 0; x < image.width; ++x) {
            const MoTechVec3 light = lightmap_texel(image, x, y);
            texels.push_back(byte_of(light.x) | byte_of(light.y) << kGreenShift |
                             byte_of(light.z) << kBlueShift | kOpaqueAlpha);
        }
    }
    return register_texture(image.width, image.height, texels);
}

/** A material that tests depth, so a nearer surface stays in front. */
MaterialHandle depth_material(TextureHandle texture, Blend blend) {
    const bool writes = blend == Blend::Opaque;
    return register_material({texture, blend, Filter::Linear, Wrap::Clamp, true, writes});
}

/** Registers one surface, its uv2 moved into the rectangle that its lightmap gives it. */
bool add_surface(const LightLevel &level, const MoTechLightSurface &source,
                 std::span<const TextureHandle> lightmaps, RoomWorld &world) {
    const MoTechLightBinding *binding =
        level.bake ? motech_light_bake_find(level.bake.get(), source.room, source.surface) : nullptr;
    RoomSurface surface{source.room, kNoMesh, kNoMaterial, {}, {}};
    std::vector<Vertex> vertices;
    vertices.reserve(source.vertex_count);
    for (const MoTechLightVertex &from : std::span{source.vertices, source.vertex_count}) {
        Vertex v{from.position.x, from.position.y, from.position.z};
        if (binding) {
            float uv[2];
            const MoTechLightImage &image = level.bake->images[binding->image];
            if (!motech_light_binding_uv(binding, &image, from.uv2, uv)) {
                return false;
            }
            v.u = uv[0];
            v.v = uv[1];
        }
        vertices.push_back(v);
        surface.points.push_back(from.position);
        surface.normals.push_back(from.normal);
    }
    surface.mesh = register_mesh(vertices, {source.indices, source.index_count});
    if (binding) {
        surface.lightmap = depth_material(lightmaps[binding->image], Blend::Opaque);
    }
    const bool textured = !binding || surface.lightmap != kNoMaterial;
    const bool registered = surface.mesh != kNoMesh && textured;
    world.surfaces.push_back(std::move(surface));
    return registered;
}

/** The light that the live lights send back from each vertex of a surface. */
std::vector<Rgb> vertex_light(const RoomSurface &surface, std::span<const MoTechLight> lights) {
    std::vector<Rgb> colors(surface.points.size(), Rgb{});
    for (size_t i = 0; i < colors.size(); ++i) {
        for (const MoTechLight &light : lights) {
            MoTechLightSample sample{};
            if (!motech_light_sample(&light, surface.points[i], &sample)) {
                continue;
            }
            const MoTechVec3 n = surface.normals[i], to = sample.to_light;
            const float facing = n.x * to.x + n.y * to.y + n.z * to.z;
            const float share = std::max(facing, 0.0f) * std::numbers::inv_pi_v<float>;
            const Rgb sent{sample.radiance.x, sample.radiance.y, sample.radiance.z};
            std::transform(sent.begin(), sent.end(), colors[i].begin(), colors[i].begin(),
                           [share](float from, float sum) { return sum + from * share; });
        }
        for (float &channel : colors[i]) {
            channel = std::min(channel, 1.0f);
        }
    }
    return colors;
}

/** Tells whether any vertex takes light. */
bool is_lit(const std::vector<Rgb> &colors) {
    return std::any_of(colors.begin(), colors.end(), [](const Rgb &color) {
        return std::any_of(color.begin(), color.end(), [](float value) { return value > 0; });
    });
}

/** The draws of one surface: its lightmap or its vertex light, then the light added over that. */
std::vector<MeshDraw> draws_of(const RoomWorld &world, const RoomSurface &surface,
                               const LightFrame &frame, const RoomView &view) {
    MeshDraw draw;
    draw.mesh = surface.mesh;
    draw.cull = Cull::None;
    std::copy(std::begin(view.view_projection), std::end(view.view_projection),
              std::begin(draw.view_projection));
    const bool baked = (frame.toggles & MOTECH_LIGHTING_BAKED) != 0;
    auto colors = vertex_light(surface, frame.lights);
    if (!baked || surface.lightmap == kNoMaterial) {
        draw.material = world.flat;
        draw.colors = std::move(colors);
        return {draw};
    }
    draw.material = surface.lightmap;
    std::vector<MeshDraw> draws{draw};
    if (is_lit(colors)) {
        draw.material = world.added;
        draw.colors = std::move(colors);
        draws.push_back(std::move(draw));
    }
    return draws;
}
} // namespace

std::string build_room_world(const LightLevel &level, RoomWorld &out) {
    if (!level.scene) {
        return "No lighting data for this level";
    }
    std::vector<TextureHandle> lightmaps;
    if (level.bake) {
        for (const auto &image : std::span{level.bake->images, level.bake->image_count}) {
            lightmaps.push_back(register_lightmap(image));
        }
    }
    RoomWorld world;
    world.flat = depth_material(kNoTexture, Blend::Opaque);
    world.added = depth_material(kNoTexture, Blend::Add);
    for (const auto &surface : std::span{level.scene->surfaces, level.scene->surface_count}) {
        if (!add_surface(level, surface, lightmaps, world)) {
            return "A surface of room " + std::to_string(surface.room) + " cannot be drawn";
        }
    }
    out = std::move(world);
    return {};
}

std::string submit_rooms(const RoomWorld &world, const RoomLighting &lighting, const RoomView &view,
                         std::vector<uint64_t> &ids) {
    if (lighting.choice.mode == MOTECH_LIGHT_BACKEND_AUTHENTIC) {
        return "Authentic lighting is drawn by the GS path";
    }
    LightFrame frame;
    if (auto error = compose_lighting(lighting.level, lighting.choice, lighting.input, frame); !error.empty()) {
        return error;
    }
    std::vector<uint64_t> submitted;
    for (const RoomSurface &surface : world.surfaces) {
        if (std::find(view.rooms.begin(), view.rooms.end(), surface.room) == view.rooms.end()) {
            continue;
        }
        for (const MeshDraw &draw : draws_of(world, surface, frame, view)) {
            const uint64_t id = submit_mesh(draw);
            if (id == 0) {
                return "The geometry of this level is no longer registered";
            }
            submitted.push_back(id);
        }
    }
    ids.insert(ids.end(), submitted.begin(), submitted.end());
    return {};
}
} // namespace dfs::renderer
