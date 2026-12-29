// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_rooms.h"
#include "level/level_shade.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <tuple>

namespace dfs::renderer {
namespace {
constexpr float kByteMax = 255.0f;
constexpr uint32_t kByteBits = 8, kTexelBytes = 4;
constexpr uint32_t kGreenShift = 8, kBlueShift = 16;
constexpr uint32_t kOpaqueAlpha = 0xff000000u;
/** The brightest light of a vertex, as the GS has it. A sun over the ambient light passes 1, and
 * the device cuts the color only after the texture, so the light keeps its tint. */
constexpr float kMaxVertexLight = 2.0f;
/** The image of a mesh that no lightmap binds. */
constexpr uint32_t kNoImage = UINT32_MAX;
/** The guest stores Z = 32768 - 32767 * z / w for z / w from -1 to 1 (windowGfx of window.c). Over
 *  a clip depth of 0 to w that is 65535 - 65534 * z / w. One step farther, so that a decal that the
 *  guest lays on a wall still passes its depth test against it. */
constexpr float kNearDepthUnits = 65534.0f, kDepthSpanUnits = 65534.0f;
constexpr GuestDepth kGuestDepth{kNearDepthUnits, kDepthSpanUnits};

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

/** Registers the RGBA8 texels of one albedo texture. */
TextureHandle register_albedo(const df::level::AlbedoTexture &albedo) {
    std::vector<uint32_t> texels(size_t{albedo.width} * albedo.height);
    for (size_t i = 0; i < texels.size(); ++i) {
        for (uint32_t c = 0; c < kTexelBytes; ++c) {
            texels[i] |= uint32_t{albedo.rgba[i * kTexelBytes + c]} << (c * kByteBits);
        }
    }
    return register_texture(albedo.width, albedo.height, texels);
}

/** One albedo texture of the level as the device takes it. */
struct Albedo {
    TextureHandle texture = kNoTexture;
    uint32_t flags = 0;
};

/** The material of one pass over an albedo. It tests depth, and the opaque pass writes it. */
MaterialHandle room_material(const Albedo &albedo, Blend blend, uint32_t pass,
                             TextureHandle lightmap) {
    const auto wraps = [&albedo](uint32_t clamp) {
        return (albedo.flags & clamp) != 0 ? Wrap::Clamp : Wrap::Repeat;
    };
    MaterialDef def;
    def.texture = albedo.texture;
    def.blend = blend;
    def.filter = (albedo.flags & df::level::kNearest) != 0 ? Filter::Nearest : Filter::Linear;
    def.wrap = wraps(df::level::kClampS);
    def.wrap_v = wraps(df::level::kClampT);
    def.depth_test = true;
    def.depth_write = blend == Blend::Opaque && pass == kOpaquePass;
    def.lightmap = lightmap;
    def.cutout = blend == Blend::Opaque;
    return register_material(def);
}

/** The textures of a level: its albedos by material number and its lightmaps by image. */
struct LevelTextures {
    std::map<uint32_t, Albedo> albedos;
    std::vector<TextureHandle> lightmaps;
};

/** The corners of a triangle, and the axes of a corner. */
constexpr uint32_t kCorners = 3, kAxes = 3;
/** The positions of a triangle, started at its least one, so that the winding stays. */
using Corners = std::array<std::array<float, kAxes>, kCorners>;

/** The vertices that are being gathered into one mesh. */
struct Gathered {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<MoTechVec3> normals;
    std::vector<MoTechVec3> insides;     /**< Each vertex, moved a little into a triangle of it. */
    std::map<Corners, size_t> triangles; /**< Where the indices of each triangle start. */
};

/** Adds a triangle. One that lies on an earlier one with the same winding takes its place, since
 *  the lightmap pass would add the light of both. */
void add_triangle(Gathered &mesh, const std::array<uint32_t, kCorners> &triangle) {
    Corners corners;
    for (size_t i = 0; i < triangle.size(); ++i) {
        const Vertex &v = mesh.vertices[triangle[i]];
        corners[i] = {v.x, v.y, v.z};
    }
    std::rotate(corners.begin(), std::min_element(corners.begin(), corners.end()), corners.end());
    const auto [at, added] = mesh.triangles.try_emplace(corners, mesh.indices.size());
    if (added) {
        mesh.indices.insert(mesh.indices.end(), triangle.begin(), triangle.end());
    } else {
        std::copy(triangle.begin(), triangle.end(),
                  mesh.indices.begin() + static_cast<std::ptrdiff_t>(at->second));
    }
}

/** A room, a pass, a material tag and a lightmap image. */
using MeshKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>;

/** Moves the corners of one triangle a little into it, those that no triangle before it moved. */
void move_inside(const MoTechLightSurface &source, uint32_t triangle,
                 std::span<MoTechVec3> insides) {
    const auto corner = [&](uint32_t c) -> const MoTechVec3 & {
        return source.vertices[source.indices[triangle + c]].position;
    };
    constexpr auto kCount = static_cast<float>(kCorners);
    const MoTechVec3 &a = corner(0), &b = corner(1), &c = corner(2);
    const MoTechVec3 middle{(a.x + b.x + c.x) / kCount, (a.y + b.y + c.y) / kCount,
                            (a.z + b.z + c.z) / kCount};
    for (uint32_t i = 0; i < kCorners; ++i) {
        const MoTechVec3 &from = corner(i);
        MoTechVec3 &inside = insides[source.indices[triangle + i]];
        if (inside.x == from.x && inside.y == from.y && inside.z == from.z) {
            inside = df::level::inside_corner(from, middle);
        }
    }
}

/** Adds one surface to the mesh of its key, its uv2 moved into the rectangle of its lightmap. */
bool gather(const LightLevel &level, const MoTechLightSurface &source,
            std::map<MeshKey, Gathered> &meshes) {
    const MoTechLightBinding *binding =
        level.bake ? motech_light_bake_find(level.bake.get(), source.room, source.surface)
                   : nullptr;
    const uint32_t pass =
        (source.flags & MOTECH_SURFACE_CAST_SHADOW) != 0 ? kOpaquePass : kTranslucentPass;
    Gathered &mesh =
        meshes[{source.room, pass, source.material, binding ? binding->image : kNoImage}];
    const auto first = static_cast<uint32_t>(mesh.vertices.size());
    for (const MoTechLightVertex &from : std::span{source.vertices, source.vertex_count}) {
        Vertex v{from.position.x, from.position.y, from.position.z, from.uv1[0], from.uv1[1]};
        if (binding) {
            float uv[2];
            const MoTechLightImage &image = level.bake->images[binding->image];
            if (!motech_light_binding_uv(binding, &image, from.uv2, uv)) {
                return false;
            }
            v.u2 = uv[0];
            v.v2 = uv[1];
        }
        mesh.vertices.push_back(v);
        mesh.normals.push_back(from.normal);
        mesh.insides.push_back(from.position);
    }
    for (uint32_t i = 0; i + kCorners <= source.index_count; i += kCorners) {
        move_inside(source, i, std::span{mesh.insides}.subspan(first));
        add_triangle(mesh, {first + source.indices[i], first + source.indices[i + 1],
                            first + source.indices[i + 2]});
    }
    return true;
}

/** Gathers every surface of a level into the meshes they are drawn as. */
std::string gather_level(const LightLevel &level, const std::map<uint32_t, Albedo> &albedos,
                         std::map<MeshKey, Gathered> &meshes) {
    for (const auto &surface : std::span{level.scene->surfaces, level.scene->surface_count}) {
        const bool textured = surface.material != df::level::kNoMaterial;
        if (textured && !albedos.contains(surface.material)) {
            return "The textures of this level do not match it";
        }
        if (!gather(level, surface, meshes)) {
            return "A surface of room " + std::to_string(surface.room) + " cannot be drawn";
        }
    }
    return {};
}

/** Gives a mesh the ambient light of its room. False for a room that has none. */
bool take_ambient(const LightLevel &level, RoomMesh &mesh) {
    const auto room = std::find_if(level.ambient.begin(), level.ambient.end(),
                                   [&mesh](const auto &r) { return r.room == mesh.room; });
    if (room == level.ambient.end()) {
        return false;
    }
    mesh.ambient = {room->color.x, room->color.y, room->color.z};
    return true;
}

/** Registers the lightmaps of the bake of a level, none without a bake. */
std::vector<TextureHandle> register_lightmaps(const LightLevel &level) {
    std::vector<TextureHandle> lightmaps;
    if (level.bake) {
        for (const auto &image : std::span{level.bake->images, level.bake->image_count}) {
            lightmaps.push_back(register_lightmap(image));
        }
    }
    return lightmaps;
}

/** Registers one gathered mesh with its materials and appends it, its lights not yet worked out.
 *  False when the registry refuses any part of it. */
bool add_mesh(const MeshKey &key, const Gathered &vertices, const LevelTextures &textures,
              RoomWorld &world) {
    const auto &[room, pass, material, image] = key;
    const Albedo albedo =
        material == df::level::kNoMaterial ? Albedo{} : textures.albedos.at(material);
    const Blend blend = pass == kOpaquePass ? Blend::Opaque : Blend::Alpha;
    RoomMesh mesh{room, pass, register_mesh(vertices.vertices, vertices.indices)};
    mesh.albedo = room_material(albedo, blend, pass, kNoTexture);
    if (image != kNoImage) {
        mesh.lit = room_material(albedo, Blend::Add, pass, textures.lightmaps[image]);
    }
    const bool plain = mesh.mesh != kNoMesh && mesh.albedo != kNoMaterial;
    const bool lit = image == kNoImage || mesh.lit != kNoMaterial;
    world.meshes.push_back(std::move(mesh));
    return plain && lit;
}

/** Tells whether the level stands in the way of a light. Only a sun has such a shadow, since a
 *  lamp reaches no further than its room. */
bool is_shaded(const MoTechLight &light) {
    return light.type == MOTECH_LIGHT_DIRECTIONAL && (light.flags & MOTECH_LIGHT_NO_SHADOW) == 0;
}

/** Adds what one light sends back from each vertex of a mesh. */
void add_light(const Gathered &mesh, const MoTechLight &light, const df::level::Shade &shade,
               std::vector<Rgb> &colors) {
    for (size_t i = 0; i < colors.size(); ++i) {
        const Vertex &at = mesh.vertices[i];
        MoTechLightSample sample{};
        if (!motech_light_sample(&light, {at.x, at.y, at.z}, &sample)) {
            continue;
        }
        const MoTechVec3 n = mesh.normals[i], to = sample.to_light;
        const float facing = n.x * to.x + n.y * to.y + n.z * to.z;
        // A facing lamp of intensity one shows a texture as it is, as the baker has it.
        float share = std::max(facing, 0.0f);
        if (share > 0.0f && is_shaded(light)) {
            share *= shade.sun_share(light, mesh.insides[i], n);
        }
        const Rgb sent{sample.radiance.x, sample.radiance.y, sample.radiance.z};
        std::transform(sent.begin(), sent.end(), colors[i].begin(), colors[i].begin(),
                       [share](float from, float sum) { return sum + from * share; });
    }
}

/** Works out the light of every lamp of the scene on a mesh. */
void light_mesh(const MoTechLightScene &scene, const df::level::Shade &shade,
                const Gathered &gathered, RoomMesh &mesh) {
    constexpr LightChoice kBaked{MOTECH_LIGHT_BACKEND_BAKED, false};
    constexpr LightChoice kDynamic{MOTECH_LIGHT_BACKEND_TRACED, false};
    mesh.fixed.assign(gathered.vertices.size(), mesh.ambient);
    std::map<uint32_t, std::vector<Rgb>> live;
    for (const auto &entry : std::span{scene.lights, scene.light_count}) {
        if (!light_is_live(entry, kDynamic)) {
            continue;
        }
        if (!light_is_live(entry, kBaked)) {
            add_light(gathered, entry.light, shade, mesh.fixed);
            continue;
        }
        auto &colors = live[entry.group];
        colors.resize(gathered.vertices.size(), Rgb{});
        add_light(gathered, entry.light, shade, colors);
    }
    for (auto &[group, colors] : live) {
        mesh.live.push_back({group, std::move(colors)});
    }
}

/** The colors of the live lights of a mesh in the room colors of this frame. */
std::vector<Rgb> live_colors(const RoomMesh &mesh, const RoomFrame &frame,
                             std::vector<Rgb> colors) {
    for (const LiveLight &light : mesh.live) {
        const auto room = std::find_if(frame.rooms.begin(), frame.rooms.end(),
                                       [&light](const auto &r) { return r.room == light.group; });
        const MoTechVec3 scale = room == frame.rooms.end() ? MoTechVec3{1, 1, 1} : room->scale;
        const Rgb scales{scale.x, scale.y, scale.z};
        for (size_t i = 0; i < colors.size(); ++i) {
            for (size_t c = 0; c < kRgbFloats; ++c) {
                colors[i][c] += light.colors[i][c] * scales[c];
            }
        }
    }
    for (Rgb &color : colors) {
        for (float &channel : color) {
            channel = std::min(channel, kMaxVertexLight);
        }
    }
    return colors;
}

/** Appends the draws of one mesh: its albedo lit at the vertices, and in Baked its albedo times
 *  its lightmap added over that. The vertex pass comes first and replaces what lies under it, so
 *  surfaces that overlap do not add up their ambient light. */
void draws_of(const RoomMesh &mesh, const RoomFrame &frame, std::vector<MeshDraw> &out) {
    MeshDraw draw;
    draw.mesh = mesh.mesh;
    draw.cull = Cull::None;
    draw.guest_depth = kGuestDepth;
    std::copy(std::begin(frame.view_projection), std::end(frame.view_projection),
              std::begin(draw.view_projection));
    draw.tick_view = frame.tick_view;
    const bool baked = frame.mode == MOTECH_LIGHT_BACKEND_BAKED;
    draw.material = mesh.albedo;
    // The bake holds the fixed lamps, so the vertices of Baked start from the ambient light alone.
    draw.colors = live_colors(
        mesh, frame, baked ? std::vector<Rgb>(mesh.fixed.size(), mesh.ambient) : mesh.fixed);
    out.push_back(draw);
    if (baked && mesh.lit != kNoMaterial) {
        draw.material = mesh.lit;
        draw.colors.clear();
        out.push_back(std::move(draw));
    }
}
} // namespace

std::string build_room_world(const LightLevel &level, RoomWorld &out) {
    if (!level.scene) {
        return "No lighting data for this level";
    }
    LevelTextures textures;
    for (const auto &texture : level.albedo) {
        textures.albedos[texture.material] = {register_albedo(texture), texture.flags};
    }
    std::map<MeshKey, Gathered> gathered;
    if (auto error = gather_level(level, textures.albedos, gathered); !error.empty()) {
        return error;
    }
    textures.lightmaps = register_lightmaps(level);
    const df::level::Shade shade({level.scene->surfaces, level.scene->surface_count});
    RoomWorld world;
    for (const auto &[key, vertices] : gathered) {
        if (!add_mesh(key, vertices, textures, world)) {
            return "A surface of room " + std::to_string(std::get<0>(key)) + " cannot be drawn";
        }
        if (!take_ambient(level, world.meshes.back())) {
            return "The lighting data of this level does not match it";
        }
        light_mesh(*level.scene, shade, vertices, world.meshes.back());
    }
    out = std::move(world);
    return {};
}

uint64_t submit_room(const RoomWorld &world, const RoomFrame &frame, uint32_t room, uint32_t pass) {
    std::vector<MeshDraw> draws;
    for (const RoomMesh &mesh : world.meshes) {
        if (mesh.room == room && mesh.pass == pass) {
            draws_of(mesh, frame, draws);
        }
    }
    return submit_meshes(std::move(draws));
}

bool RoomPath::take(const LightChoice &choice, uint32_t level, const LightFiles &files,
                    std::string &why) {
    why.clear();
    // The guest sends the list of a tick as late as the next one, and the raster thread holds a
    // field of packets, so a draw of three ticks ago has been drawn.
    release_draws_before(marks_[0], DrawKind::Mesh);
    release_draws_before(marks_[0], DrawKind::Mark);
    marks_ = {marks_[1], next_draw_id()};
    if (choice.mode == MOTECH_LIGHT_BACKEND_AUTHENTIC) {
        return false;
    }
    const Built wanted{level, choice.mode, registry_epoch()};
    if (built_ != wanted) {
        built_ = wanted;
        world_ = {};
        frame_ = {};
        frame_.mode = choice.mode;
        LightLevel loaded;
        why = load_light_level(level, files, loaded);
        if (why.empty()) {
            why = missing_lighting(loaded, choice);
        }
        if (why.empty()) {
            why = build_room_world(loaded, world_);
        }
        ready_ = why.empty();
    }
    return ready_;
}

void RoomPath::view(std::span<const float, sys::kMatrixFloats> view_projection,
                    const std::optional<sys::TickView> &tick_view, std::vector<RoomScale> rooms) {
    std::copy(view_projection.begin(), view_projection.end(), std::begin(frame_.view_projection));
    frame_.tick_view = tick_view;
    frame_.rooms = std::move(rooms);
}

uint64_t RoomPath::draw(uint32_t room, uint32_t pass) const {
    return ready_ ? submit_room(world_, frame_, room, pass) : 0;
}
} // namespace dfs::renderer
