// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_rooms.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <tuple>
#include <utility>

extern "C" {
#include <motech/mat4.h>
#include <motech/world.h>
}

namespace dfs::renderer {
/** When a chunk is drawn, and the color that its room gives it then. */
enum class Tint : uint8_t {
    Still,     /**< Always, as it is. */
    Live,      /**< Always, in the color of the lights of its room. */
    Untinted,  /**< Under Authentic while the game does not tint its room. */
    Floor,     /**< While it does: the part of the painted light that no tint takes away. */
    AboveFloor /**< While it does: the rest, in the tint. */
};

/** One chunk of the World. Its material number is its place in the list, so the chunks stand in the
 *  order of the pieces and their vertices follow one another as the pieces have them. */
struct RoomChunk {
    MaterialHandle material = kNoMaterial;
    uint32_t pass = kOpaquePass;
    Tint tint = Tint::Still;
    uint32_t room = 0;  /**< The room whose color tints it. */
    uint32_t group = 0; /**< The group of its room and pass in the World. */
};

/** The loaded World of a level, its mesh in the registry and what each of its chunks is drawn with.
 */
struct RoomGeometry {
    std::vector<RoomChunk> chunks;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> groups; /**< The group of a room and pass. */
    std::vector<std::array<float, 2>> uv2; /**< The lightmap place of each vertex, until load. */
    MeshHandle mesh = kNoMesh;
    const RoomFrame *frame = nullptr;     /**< Of the draw that runs. */
    std::vector<MeshDraw> *out = nullptr; /**< Of the draw that runs. */
    /** Declared last, so it goes before what its device reads. */
    std::unique_ptr<MoTechWorld, decltype(&motech_world_destroy)> world{nullptr,
                                                                        motech_world_destroy};
};

namespace {
constexpr float kByteMax = 255.0f;
constexpr uint32_t kByteBits = 8, kTexelBytes = 4;
constexpr uint32_t kGreenShift = 8, kBlueShift = 16;
constexpr uint32_t kOpaqueAlpha = 0xff000000u;
/** The place of the alpha in a color, after its red, green and blue. */
constexpr size_t kAlphaAt = kRgbFloats;
/** The brightest light of a vertex, as the GS has it. A sunlit vertex passes 1, and the device cuts
 * the color only after the texture, so the light keeps its tint. */
constexpr float kMaxVertexLight = 2.0f;
/** The least light that a tint leaves a painted channel: 15 of the 128 that count as full, the mask
 *  of every RoomLight (roomlightRestart of roomlight.c). */
constexpr float kTintFloor = 15.0f / 128.0f;
constexpr const char *kUnmatched = "The lighting data of this level does not match it";
/** The image of a mesh that no lightmap binds. */
constexpr uint32_t kNoImage = UINT32_MAX;
/** The guest stores Z = 32768 - 32767 * z / w for z / w from -1 to 1 (windowGfx of window.c). Over
 *  a clip depth of 0 to w that is 65535 - 65534 * z / w. One step farther, so that a decal that the
 *  guest lays on a wall still passes its depth test against it. */
constexpr float kNearDepthUnits = 65534.0f, kDepthSpanUnits = 65534.0f;
constexpr GuestDepth kGuestDepth{kNearDepthUnits, kDepthSpanUnits};
/** A blended surface takes the depth of the guest itself. A pane of glass may lie on an environment
 *  mapped surface, which the guest draws, and one step farther would hide the pane behind it. */
constexpr GuestDepth kBlendedDepth{kNearDepthUnits + 1.0f, kDepthSpanUnits};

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

/** The material of one pass over an albedo. It tests depth, and the opaque pass writes it. Light
 *  added to an opaque surface is added whole, since the surface shows whole whatever its alpha. */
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
    def.cutout = pass == kOpaquePass && lightmap == kNoTexture;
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
    std::vector<Rgb> painted;            /**< The light that Authentic shows on each vertex. */
    std::vector<Rgb> baked;              /**< What the lightmap sends around each vertex. */
    std::vector<Rgb> peak;               /**< What it sends to the brightest place there. */
    std::map<Corners, size_t> triangles; /**< Where the indices of each triangle start. */
    bool blended = false;                /**< The painted alpha covers what lies under it. */
};

/** A place on a grid and the way its surface faces. Corners of neighbouring surfaces that share
 * both count as one, so no edge shows between them. */
using CornerKey = std::array<int32_t, size_t{2} * kAxes>;
/** The steps of that grid in a world unit, and those of a normal of length one. */
constexpr float kPlaceSteps = 64.0f, kFacingSteps = 16.0f;

/** The key of a vertex. */
CornerKey corner_key(const MoTechLightVertex &vertex) {
    const auto step = [](float value, float steps) {
        return static_cast<int32_t>(std::lround(value * steps));
    };
    const MoTechVec3 &p = vertex.position, &n = vertex.normal;
    return {step(p.x, kPlaceSteps),  step(p.y, kPlaceSteps),  step(p.z, kPlaceSteps),
            step(n.x, kFacingSteps), step(n.y, kFacingSteps), step(n.z, kFacingSteps)};
}

/** The light of the bake around one corner, each place of it counted by its nearness and area. */
struct CornerLight {
    Rgb sum{}, peak{};
    float weight = 0;

    void add(const MoTechVec3 &light, float share) {
        const Rgb channels{light.x, light.y, light.z};
        for (size_t c = 0; c < kRgbFloats; ++c) {
            sum[c] += channels[c] * share;
            peak[c] = std::max(peak[c], channels[c]);
        }
        weight += share;
    }
    Rgb mean() const {
        return {sum[0] / weight, sum[1] / weight, sum[2] / weight};
    }
};
using BakedCorners = std::map<CornerKey, CornerLight>;

/** Each side of a triangle is cut into this many parts, and the lightmap is read in the middle of
 *  every small triangle. A single texel at a corner often lies in the crease of two walls and tells
 *  nothing of the light beside it. */
constexpr uint32_t kCuts = 4;

/** The area of a triangle. */
float area_of(const MoTechVec3 &a, const MoTechVec3 &b, const MoTechVec3 &c) {
    const MoTechVec3 u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
    return std::hypot(u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x) / 2.0f;
}

/** One triangle of a surface whose lightmap is read. */
struct BakedTriangle {
    const LightLevel &level;
    const MoTechLightSurface &surface;
    uint32_t first; /**< Where its indices start. */

    const MoTechLightVertex &corner(uint32_t c) const {
        return surface.vertices[surface.indices[first + c]];
    }
};

/** Adds the lightmap at one place of a triangle, given by its shares of the corners, to those. */
void add_place(const BakedTriangle &triangle, const std::array<float, kCorners> &shares, float area,
               BakedCorners &corners) {
    float uv[2] = {};
    for (uint32_t c = 0; c < kCorners; ++c) {
        uv[0] += triangle.corner(c).uv2[0] * shares[c];
        uv[1] += triangle.corner(c).uv2[1] * shares[c];
    }
    const MoTechLightSurface &surface = triangle.surface;
    const auto light = sample_lightmap(triangle.level, surface.room, surface.surface, uv);
    for (uint32_t c = 0; light && c < kCorners; ++c) {
        corners[corner_key(triangle.corner(c))].add(*light, shares[c] * area);
    }
}

/** Adds the lightmap over one triangle to its corners. */
void add_baked(const BakedTriangle &triangle, BakedCorners &corners) {
    const float area = area_of(triangle.corner(0).position, triangle.corner(1).position,
                               triangle.corner(2).position);
    constexpr auto kSides = static_cast<float>(kCuts), kThird = 1.0f / static_cast<float>(kCorners);
    for (uint32_t row = 0; row < kCuts; ++row) {
        // Every row holds small triangles that point up and, one fewer, those between them.
        for (uint32_t small = 0; small < 2 * (kCuts - row) - 1; ++small) {
            const float inset = small % 2 == 0 ? kThird : 2.0f * kThird;
            const uint32_t column = small / 2;
            const float b = (static_cast<float>(column) + inset) / kSides;
            const float c = (static_cast<float>(row) + inset) / kSides;
            add_place(triangle, {1.0f - b - c, b, c}, area, corners);
        }
    }
}

/** Works out what the bake of a level sends around each corner of its surfaces. */
BakedCorners baked_corners(const LightLevel &level) {
    BakedCorners corners;
    for (const auto &surface : std::span{level.scene->surfaces, level.scene->surface_count}) {
        if (!motech_light_bake_find(level.bake.get(), surface.room, surface.surface)) {
            continue;
        }
        for (uint32_t i = 0; i + kCorners <= surface.index_count; i += kCorners) {
            add_baked({level, surface, i}, corners);
        }
    }
    return corners;
}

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

/** What the surfaces of a level are gathered from. */
struct Source {
    const LightLevel &level;
    const std::map<uint32_t, Albedo> &albedos;
    BakedCorners baked;
    bool lightmapped; /**< The mode draws the lightmaps. */
};

/** Moves one coordinate of an image off the outer half texel of a rectangle in it. The rectangles
 * of other surfaces touch it, and the filter of the device would mix their light in there. */
float inside_rect(float at, uint32_t start, uint32_t length, uint32_t side) {
    const auto first = static_cast<float>(start) + 0.5f;
    const float last = static_cast<float>(start + length) - 0.5f;
    return std::clamp(at * static_cast<float>(side), first, last) / static_cast<float>(side);
}

/** Adds one vertex to a mesh, its uv2 moved into the rectangle of its lightmap. Its alpha covers
 *  what lies under it in the blended pass alone. */
bool gather_vertex(const Source &source, const MoTechLightBinding *binding,
                   const MoTechLightVertex &from, const df::level::Painted &painted,
                   Gathered &mesh) {
    Vertex v{from.position.x, from.position.y, from.position.z, from.uv1[0], from.uv1[1]};
    v.a = mesh.blended ? painted.alpha : 1.0f;
    Rgb baked{}, peak{};
    if (binding) {
        float uv[2];
        const MoTechLightImage &image = source.level.bake->images[binding->image];
        if (!motech_light_binding_uv(binding, &image, from.uv2, uv)) {
            return false;
        }
        v.u2 = inside_rect(uv[0], binding->x, binding->width, image.width);
        v.v2 = inside_rect(uv[1], binding->y, binding->height, image.height);
        if (const auto at = source.baked.find(corner_key(from)); at != source.baked.end()) {
            baked = at->second.mean();
            peak = at->second.peak;
        }
    }
    mesh.vertices.push_back(v);
    mesh.normals.push_back(from.normal);
    mesh.painted.push_back({painted.color.x, painted.color.y, painted.color.z});
    mesh.baked.push_back(baked);
    mesh.peak.push_back(peak);
    return true;
}

/** Adds one surface to the mesh of its key. painted holds the light of its vertices. */
bool gather(const Source &source, const MoTechLightSurface &surface,
            std::span<const df::level::Painted> painted, std::map<MeshKey, Gathered> &meshes) {
    const MoTechLightBinding *binding =
        source.lightmapped
            ? motech_light_bake_find(source.level.bake.get(), surface.room, surface.surface)
            : nullptr;
    const uint32_t pass =
        (surface.flags & MOTECH_SURFACE_CAST_SHADOW) != 0 ? kOpaquePass : kTranslucentPass;
    Gathered &mesh =
        meshes[{surface.room, pass, surface.material, binding ? binding->image : kNoImage}];
    mesh.blended = pass == kTranslucentPass;
    const auto first = static_cast<uint32_t>(mesh.vertices.size());
    for (uint32_t i = 0; i < surface.vertex_count; ++i) {
        if (!gather_vertex(source, binding, surface.vertices[i], painted[i], mesh)) {
            return false;
        }
    }
    for (uint32_t i = 0; i + kCorners <= surface.index_count; i += kCorners) {
        add_triangle(mesh, {first + surface.indices[i], first + surface.indices[i + 1],
                            first + surface.indices[i + 2]});
    }
    return true;
}

/** Gathers every surface of a level into the meshes they are drawn as. */
std::string gather_level(const Source &source, std::map<MeshKey, Gathered> &meshes) {
    std::span<const df::level::Painted> painted = source.level.painted;
    const MoTechLightScene &scene = *source.level.scene;
    for (const auto &surface : std::span{scene.surfaces, scene.surface_count}) {
        const bool textured = surface.material != df::level::kNoMaterial &&
                              surface.material != df::level::kReflectionMaterial;
        if (textured && !source.albedos.contains(surface.material)) {
            return "The textures of this level do not match it";
        }
        if (painted.size() < surface.vertex_count) {
            return kUnmatched;
        }
        // The game draws an environment mapped surface itself, under the light of Authentic.
        const bool drawn = surface.material != df::level::kReflectionMaterial;
        if (drawn && !gather(source, surface, painted.first(surface.vertex_count), meshes)) {
            return "A surface of room " + std::to_string(surface.room) + " cannot be drawn";
        }
        painted = painted.subspan(surface.vertex_count);
    }
    return painted.empty() ? std::string() : std::string(kUnmatched);
}

/** Registers the lightmaps of a bake. */
std::vector<TextureHandle> register_lightmaps(const MoTechLightBake &bake) {
    std::vector<TextureHandle> lightmaps;
    for (const auto &image : std::span{bake.images, bake.image_count}) {
        lightmaps.push_back(register_lightmap(image));
    }
    return lightmaps;
}

/** The dimmed light of one group on each vertex of a mesh, at the full color of its room. */
struct LiveLight {
    uint32_t group;
    std::vector<Rgb> colors;
};

/** The parts of the light of a mesh, which together are the light painted on it. */
struct MeshLight {
    std::vector<Rgb> ambient{};    /**< The painted light that no light of the mode sends. */
    std::vector<Rgb> dimmed{};     /**< The share of the lightmap that each vertex lets by. */
    std::vector<LiveLight> live{}; /**< The lights that stay live in every mode. */
};

/** Adds what one light sends back from each vertex of a mesh. */
void add_light(const Gathered &mesh, const MoTechLight &light, std::vector<Rgb> &colors) {
    for (size_t i = 0; i < colors.size(); ++i) {
        const Vertex &at = mesh.vertices[i];
        MoTechLightSample sample{};
        if (!motech_light_sample(&light, {at.x, at.y, at.z}, &sample)) {
            continue;
        }
        const MoTechVec3 n = mesh.normals[i], to = sample.to_light;
        // A facing lamp of intensity one shows a texture as it is, as the baker has it.
        const float share = std::max(n.x * to.x + n.y * to.y + n.z * to.z, 0.0f);
        const Rgb sent{sample.radiance.x, sample.radiance.y, sample.radiance.z};
        std::transform(sent.begin(), sent.end(), colors[i].begin(), colors[i].begin(),
                       [share](float from, float sum) { return sum + from * share; });
    }
}

/** Works out the light of every live group of the scene on a mesh, at its full color. */
std::vector<LiveLight> live_lights(const MoTechLightScene &scene, const Gathered &gathered) {
    constexpr LightChoice kBaked{MOTECH_LIGHT_BACKEND_BAKED, false};
    std::map<uint32_t, std::vector<Rgb>> groups;
    for (const auto &entry : std::span{scene.lights, scene.light_count}) {
        if (light_is_live(entry, kBaked)) {
            auto &colors = groups[entry.group];
            colors.resize(gathered.vertices.size(), Rgb{});
            add_light(gathered, entry.light, colors);
        }
    }
    std::vector<LiveLight> live;
    for (auto &[group, colors] : groups) {
        live.push_back({group, std::move(colors)});
    }
    return live;
}

/** The brightest place of a lightmap rises over the painted light by this share of it at most. A
 * wide triangle that lies partly in a shadow has one painted light and two baked ones, and without
 * a limit its lit part is far brighter than the artists ever painted it. */
constexpr float kMostRise = 0.1f;

/** Fits the lights of one channel of one vertex to the light painted there. The rest is ambient,
 * and lights that send more than was painted are dimmed to it. The mean around the vertex is the
 * painted light in either case. */
void fit_channel(const Gathered &gathered, size_t vertex, size_t channel, MeshLight &mesh) {
    const float painted = gathered.painted[vertex][channel];
    const float baked = gathered.baked[vertex][channel];
    float live = 0;
    for (const LiveLight &light : mesh.live) {
        live += light.colors[vertex][channel];
    }
    const float sent = baked + live;
    const float share = sent > painted ? painted / sent : 1.0f;
    const float rise = gathered.peak[vertex][channel] - baked, most = painted * kMostRise;
    const float dimmed = share * rise > most ? most / rise : share;
    mesh.ambient[vertex][channel] = std::max(painted - baked * dimmed - live * share, 0.0f);
    mesh.dimmed[vertex][channel] = dimmed;
    for (LiveLight &light : mesh.live) {
        light.colors[vertex][channel] *= share;
    }
}

/** Works out the light of a mesh, so that all of it together is the light painted on the mesh. */
MeshLight light_mesh(const MoTechLightScene &scene, const Gathered &gathered) {
    MeshLight mesh;
    mesh.live = live_lights(scene, gathered);
    mesh.ambient.resize(gathered.vertices.size());
    mesh.dimmed.resize(gathered.vertices.size());
    for (size_t vertex = 0; vertex < gathered.vertices.size(); ++vertex) {
        for (size_t channel = 0; channel < kRgbFloats; ++channel) {
            fit_channel(gathered, vertex, channel, mesh);
        }
    }
    return mesh;
}

/** The pieces of a level as World takes them, which borrow these lists. */
struct Pieces {
    std::vector<std::vector<MoTechSceneVertex>> vertices;
    std::vector<std::vector<uint32_t>> indices;
    std::vector<uint32_t> groups;
};

/** What the meshes of a level are lit and drawn with. */
struct LevelLook {
    const LevelTextures &textures;
    const MoTechLightScene &scene;
    int mode;
};

/** The World of a level while its passes are gathered. */
struct Loading {
    Pieces pieces;
    RoomGeometry &geometry;
};

/** Adds one pass over a gathered mesh with these colors on its vertices. */
void add_piece(const Gathered &mesh, const std::vector<Rgb> &colors, const RoomChunk &chunk,
               Loading &to) {
    std::vector<MoTechSceneVertex> &out = to.pieces.vertices.emplace_back();
    out.reserve(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const Vertex &from = mesh.vertices[i];
        const auto cut = [&colors, i](size_t c) { return std::min(colors[i][c], kMaxVertexLight); };
        out.push_back({{from.x, from.y, from.z},
                       mesh.normals[i],
                       from.u,
                       from.v,
                       {cut(0), cut(1), cut(2), from.a}});
        to.geometry.uv2.push_back({from.u2, from.v2});
    }
    to.pieces.indices.push_back(mesh.indices);
    to.pieces.groups.push_back(chunk.group);
    to.geometry.chunks.push_back(chunk);
}

/** Says whether a light sends anything to a mesh. */
bool reaches(const LiveLight &light) {
    return std::any_of(light.colors.begin(), light.colors.end(),
                       [](const Rgb &color) { return color != Rgb{}; });
}

/** The two parts of the painted light of a tinted room. The game shows a channel c under a share f
 *  as the lesser of c and 15 + (c - 15) * f (vtxlistcolour of roomlight.c), which is the part of c
 *  up to 15 and f times the part above it. */
std::array<std::vector<Rgb>, 2> split_at_floor(const std::vector<Rgb> &painted) {
    std::array<std::vector<Rgb>, 2> parts{painted, painted};
    for (size_t i = 0; i < painted.size(); ++i) {
        for (size_t c = 0; c < kRgbFloats; ++c) {
            const float light = std::min(painted[i][c], kMaxVertexLight);
            parts[0][i][c] = std::min(light, kTintFloor);
            parts[1][i][c] = light - parts[0][i][c];
        }
    }
    return parts;
}

/** Adds the passes of one gathered mesh. First its albedo under the ambient light, which replaces
 *  what lies under it, so surfaces that overlap do not add up their ambient light. Then its albedo
 *  under each live light, added. In Baked the albedo times the lightmap is added last. Authentic
 *  has the painted light as one pass, and as two for the ticks in which the game tints the room.
 *  False when the registry refuses a material. */
bool add_mesh(const MeshKey &key, const Gathered &mesh, const LevelLook &look, Loading &to) {
    const auto &[room, pass, material, image] = key;
    const Albedo albedo =
        material == df::level::kNoMaterial ? Albedo{} : look.textures.albedos.at(material);
    const Blend blend = pass == kOpaquePass ? Blend::Opaque : Blend::Alpha;
    auto &groups = to.geometry.groups;
    const uint32_t group =
        groups.try_emplace({room, pass}, static_cast<uint32_t>(groups.size())).first->second;
    const MaterialHandle base = room_material(albedo, blend, pass, kNoTexture);
    const MaterialHandle over = room_material(albedo, Blend::Add, pass, kNoTexture);
    bool registered = base != kNoMaterial && over != kNoMaterial;
    const auto add = [&](const std::vector<Rgb> &colors, MaterialHandle handle, Tint tint,
                         uint32_t from) {
        add_piece(mesh, colors, {handle, pass, tint, from, group}, to);
    };
    if (look.mode == MOTECH_LIGHT_BACKEND_AUTHENTIC) {
        const auto parts = split_at_floor(mesh.painted);
        add(mesh.painted, base, Tint::Untinted, room);
        add(parts[0], base, Tint::Floor, room);
        add(parts[1], over, Tint::AboveFloor, room);
        return registered;
    }
    const MeshLight light = light_mesh(look.scene, mesh);
    add(light.ambient, base, Tint::Still, room);
    for (const LiveLight &live : light.live) {
        if (reaches(live)) {
            add(live.colors, over, Tint::Live, live.group);
        }
    }
    if (image != kNoImage) {
        const MaterialHandle lit =
            room_material(albedo, Blend::Add, pass, look.textures.lightmaps[image]);
        registered = registered && lit != kNoMaterial;
        add(light.dimmed, lit, Tint::Still, room);
    }
    return registered;
}

/** Registers the one mesh of the level, with the lightmap place that World does not carry. Every
 *  piece is a recolor piece, so World welds no vertex and keeps them in the order of the pieces,
 *  which is the order of uv2. */
int create_room_mesh(void *self, const MoTechWorldMesh *from, uint32_t *out) {
    auto &geometry = *static_cast<RoomGeometry *>(self);
    if (from->vertex_count != geometry.uv2.size()) {
        return MOTECH_ERR_CONTRACT;
    }
    std::vector<Vertex> vertices;
    vertices.reserve(from->vertex_count);
    for (uint32_t i = 0; i < from->vertex_count; ++i) {
        const MoTechSceneVertex &v = from->vertices[i];
        vertices.push_back({v.position.x, v.position.y, v.position.z, v.u, v.v, v.color[0],
                            v.color[1], v.color[2], v.color[kAlphaAt], geometry.uv2[i][0],
                            geometry.uv2[i][1]});
    }
    geometry.mesh = register_mesh(vertices, {from->indices, from->index_count});
    if (geometry.mesh == kNoMesh) {
        return MOTECH_ERR_INVALID;
    }
    *out = geometry.mesh + 1; // World takes 0 for no mesh
    return MOTECH_OK;
}

/** No vertex of a room changes after the load. */
int recolor_room_mesh(void *, uint32_t, uint32_t, const float *, uint32_t) {
    return MOTECH_ERR_UNSUPPORTED;
}

/** A submit has one view, and its frame is set before the draw. */
int begin_room_view(void *, size_t, const MoTechWorldView *) {
    return MOTECH_OK;
}

/** The registry owns the mesh and drops it at registry_clear. */
void destroy_room_mesh(void *, uint32_t) {}

/** The color and the alpha that a draw is multiplied by. */
using TintColor = std::array<float, sys::kColorChannels>;
constexpr TintColor kNoTint{1, 1, 1, 1};

/** The color of a chunk in this frame, none when it is not drawn. A room that is not named is full
 *  and not tinted. The game tints the alpha too, which shows in the blended pass alone. */
std::optional<TintColor> tint_of(const RoomFrame &frame, const RoomChunk &chunk) {
    if (chunk.tint == Tint::Still) {
        return kNoTint;
    }
    const auto named = std::find_if(frame.rooms.begin(), frame.rooms.end(),
                                    [&chunk](const auto &r) { return r.room == chunk.room; });
    const RoomScale room = named == frame.rooms.end() ? RoomScale{chunk.room, {1, 1, 1}} : *named;
    if (chunk.tint == Tint::Live) {
        return TintColor{room.scale.x, room.scale.y, room.scale.z, 1};
    }
    const bool tinted = room.painted != kNoTint;
    if (tinted == (chunk.tint == Tint::Untinted)) {
        return std::nullopt;
    }
    TintColor color = chunk.tint == Tint::AboveFloor ? room.painted : kNoTint;
    color.back() = chunk.pass == kTranslucentPass ? room.painted.back() : 1.0f;
    return color;
}

/** Takes one chunk of the World as one mesh draw. */
int draw_room_chunk(void *self, const MoTechWorldDraw *from) {
    auto &geometry = *static_cast<RoomGeometry *>(self);
    const RoomChunk &chunk = geometry.chunks[from->material];
    const RoomFrame &frame = *geometry.frame;
    const auto tint = tint_of(frame, chunk);
    if (!tint) {
        return MOTECH_OK;
    }
    MeshDraw draw;
    draw.mesh = geometry.mesh;
    draw.material = chunk.material;
    draw.first_index = from->first_index;
    draw.index_count = from->index_count;
    draw.cull = Cull::None;
    draw.resident = true;
    draw.guest_depth = chunk.pass == kTranslucentPass ? kBlendedDepth : kGuestDepth;
    std::copy(std::begin(frame.view_projection), std::end(frame.view_projection),
              std::begin(draw.view_projection));
    draw.tick_view = frame.tick_view;
    draw.tint = *tint;
    geometry.out->push_back(std::move(draw));
    return MOTECH_OK;
}

/** Uploads the pieces of a level as its World. */
bool load_world(const Pieces &pieces, RoomGeometry &geometry) {
    std::vector<MoTechWorldPiece> list;
    list.reserve(pieces.groups.size());
    for (size_t i = 0; i < pieces.groups.size(); ++i) {
        list.push_back({pieces.vertices[i].data(), pieces.indices[i].data(),
                        static_cast<uint32_t>(pieces.vertices[i].size()),
                        static_cast<uint32_t>(pieces.indices[i].size()), static_cast<uint32_t>(i),
                        pieces.groups[i], 1});
    }
    const MoTechWorldLevel level{MOTECH_TABLE_HEADER(MoTechWorldLevel),
                                 list.data(),
                                 nullptr,
                                 static_cast<uint32_t>(list.size()),
                                 0,
                                 static_cast<uint32_t>(geometry.groups.size()),
                                 0};
    const MoTechWorldDevice device{MOTECH_TABLE_HEADER(MoTechWorldDevice),
                                   &geometry,
                                   create_room_mesh,
                                   recolor_room_mesh,
                                   begin_room_view,
                                   draw_room_chunk,
                                   destroy_room_mesh};
    MoTechWorld *world = nullptr;
    if (motech_world_create(&level, &device, &world) != MOTECH_OK) {
        return false;
    }
    geometry.world.reset(world);
    geometry.uv2 = {};
    return true;
}

/** A view that sees every point, column major. The guest names the rooms to draw, and a mesh that
 *  the view of its tick misses may be seen by a later view, so World culls no chunk here. */
constexpr float kSeeAll[MOTECH_MATRIX_FLOATS] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.5f, 1};
} // namespace

std::string build_room_world(const LightLevel &level, int mode, RoomWorld &out) {
    if (!level.scene) {
        return "No lighting data for this level";
    }
    const bool lightmapped = mode == MOTECH_LIGHT_BACKEND_BAKED && level.bake;
    LevelTextures textures;
    for (const auto &texture : level.albedo) {
        textures.albedos[texture.material] = {register_albedo(texture), texture.flags};
    }
    const Source source{level, textures.albedos,
                        lightmapped ? baked_corners(level) : BakedCorners{}, lightmapped};
    std::map<MeshKey, Gathered> gathered;
    if (auto error = gather_level(source, gathered); !error.empty()) {
        return error;
    }
    if (lightmapped) {
        textures.lightmaps = register_lightmaps(*level.bake);
    }
    auto geometry = std::make_shared<RoomGeometry>();
    Loading loading{{}, *geometry};
    for (const auto &[key, mesh] : gathered) {
        if (!add_mesh(key, mesh, {textures, *level.scene, mode}, loading)) {
            return "A surface of room " + std::to_string(std::get<0>(key)) + " cannot be drawn";
        }
    }
    // A level whose surfaces the guest all draws itself has no World.
    if (!loading.pieces.groups.empty() && !load_world(loading.pieces, *geometry)) {
        return "The rooms of this level cannot be loaded";
    }
    out.geometry = std::move(geometry);
    return {};
}

uint64_t submit_room(const RoomWorld &world, const RoomFrame &frame, uint32_t room, uint32_t pass) {
    RoomGeometry *geometry = world.geometry.get();
    if (!geometry || !geometry->world) {
        return 0;
    }
    const auto group = geometry->groups.find({room, pass});
    if (group == geometry->groups.end()) {
        return 0;
    }
    constexpr uint32_t kWordBits = 32;
    std::vector<uint32_t> shown((geometry->groups.size() + kWordBits - 1) / kWordBits);
    shown[group->second / kWordBits] = 1u << (group->second % kWordBits);
    MoTechWorldView view{};
    std::copy(std::begin(kSeeAll), std::end(kSeeAll), std::begin(view.world_to_clip));
    view.groups = shown.data();
    std::vector<MeshDraw> draws;
    geometry->frame = &frame;
    geometry->out = &draws;
    const int status = motech_world_draw(geometry->world.get(), &view, 1, 0.0f);
    geometry->frame = nullptr;
    geometry->out = nullptr;
    return status == MOTECH_OK ? submit_meshes(std::move(draws)) : 0;
}

namespace {
/** Where the parts of a name lie. The guest sends the list of a tick as late as the next one, so a
 *  name holds its tick too, and one of four ticks ago is free again. */
constexpr uint32_t kMarkShift = 56, kTickShift = 48, kViewShift = 40, kRoomShift = 8;
constexpr uint64_t kTickNames = 4;
} // namespace

bool RoomPath::take(const LightChoice &choice, std::optional<uint32_t> level,
                    const LightFiles &files, std::string &why) {
    why.clear();
    // The guest sends the list of a tick as late as the next one, and the raster thread holds a
    // field of packets, so a draw of three ticks ago has been drawn.
    release_draws_before(marks_[0], DrawKind::Mesh);
    release_draws_before(marks_[0], DrawKind::Mark);
    marks_ = {marks_[1], next_draw_id()};
    views_ = 0;
    named_ = 0;
    ++ticks_;
    if (!level) {
        return false;
    }
    const Built wanted{*level, choice.mode, registry_epoch()};
    if (built_ != wanted) {
        built_ = wanted;
        ticks_ = 0;
        world_ = {};
        frame_ = {};
        LightLevel loaded;
        why = load_light_level(*level, files, loaded);
        const std::string missing = why.empty() ? missing_lighting(loaded, choice) : why;
        // A level without light data is how Authentic starts, so it says nothing then.
        if (why.empty() && choice.mode != MOTECH_LIGHT_BACKEND_AUTHENTIC) {
            why = missing;
        }
        if (missing.empty()) {
            why = build_room_world(loaded, choice.mode, world_);
        }
        ready_ = why.empty() && missing.empty();
    }
    return ready_;
}

void RoomPath::view(std::span<const float, sys::kMatrixFloats> view_projection,
                    const std::optional<sys::TickView> &tick_view, std::vector<RoomScale> rooms) {
    std::copy(view_projection.begin(), view_projection.end(), std::begin(frame_.view_projection));
    frame_.tick_view = tick_view;
    frame_.rooms = std::move(rooms);
    ++views_;
}

uint64_t RoomPath::draw(uint32_t room, uint32_t pass) const {
    if (!ready_) {
        return 0;
    }
    const uint64_t name = kDrawNameBit | (ticks_ % kTickNames) << kTickShift |
                          views_ << kViewShift | uint64_t{room} << kRoomShift | pass;
    return name_draw(name, submit_room(world_, frame_, room, pass));
}

uint64_t RoomPath::mark(const std::optional<WorldMark> &world) {
    const uint64_t name =
        kDrawNameBit | uint64_t{1} << kMarkShift | (ticks_ % kTickNames) << kTickShift | named_++;
    return name_draw(name, submit_mark(world));
}
} // namespace dfs::renderer
