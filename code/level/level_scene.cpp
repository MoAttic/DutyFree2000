// SPDX-License-Identifier: GPL-3.0-or-later
// Surfaces and uv2 are worked out in integers, and each uv2 is one division of two small integers,
// so every machine builds the same layout from the same disc. uv1 is copied from the disc.
#include "level_scene.h"
#include "level_light.h"
#include "level_texture.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>

namespace df::level {
namespace {

/** Byte sizes of the records of a level file. */
enum Size : uint32_t {
    kRoomBytes = 44,
    kPartBytes = 80,
    kChunkBytes = 24,
    kGeometryBytes = 24,
    kPacketBytes = 16,
    kTextureBytes = 16,
    kVertexBytes = 12,
    kCoordBytes = 16,
    kColorBytes = 4,
    kLightBytes = 152
};

/** Byte positions of the fields that are read, each within its record. */
enum Field : uint32_t {
    kFileTextures = 0,
    kFileRooms = 4,
    kPartLightCount = 6,
    kPartChunks = 8,
    kPartLights = 16,
    kPartGeometry = 20,
    kGeometryPackets = 0,
    kGeometryPositions = 4,
    kGeometryCoords = 8,
    kGeometryColors = 12,
    kTextureClampS = 4,
    kTextureClampT = 8,
    kTextureFlags = 12,
    kChunkTexture = 0,
    kChunkFirstPacket = 4,
    kChunkPackets = 8,
    kChunkStart = 12,
    kChunkVertices = 16,
    kChunkFormat = 20,
    kLightDirectional = 6,
    kLightPosition = 68,
    kLightDirection = 128,
    kLightColour = 140
};

/** Limits that bound the work a broken file can ask for. */
enum Limit : uint32_t {
    kMaxRooms = 4096,
    kMaxParts = 1024,
    kMaxTextures = 4096,
    kMaxTriangles = 1u << 20,
    kMaxSurfaceTriangles = 4096,
    kMaxCoordinate = 8192
};

/** The format of an environment mapped chunk. */
constexpr int32_t kReflectiveFormat = 2;
/** The two geometry sets of a part. The second is drawn after the first, blended. */
constexpr uint32_t kGeometrySets = 2;
constexpr uint32_t kStripCountMask = 0x7fffu;
constexpr uint32_t kStripEnd = 0x8000u;
constexpr uint32_t kStripFlipBit = 16;
constexpr uint32_t kCorners = 3;
constexpr uint32_t kAxes = 3;
/** The place of the alpha in a vertex color, after red, green and blue. */
constexpr uint32_t kAlphaAt = 3;
/** The values that tell two corners of one place apart: both of uv1 and the alpha. */
constexpr uint32_t kCornerValues = 3;
/** Positions are compared on a grid of this many steps a world unit. */
constexpr double kGrid = 64.0;
/** A vertex this many grid steps off a plane still lies in it. */
constexpr int64_t kPlaneSlack = 1;
/** The game lights a point up to this far from a light. */
constexpr float kLightRange = 20.0f;
/** The GS shows a texture as it is under a vertex color byte of 128. */
constexpr float kVertexScale = 1.0f / 128.0f;
constexpr float kColourScale = 1.0f / 255.0f;
/** A light that faces one way lights the half space ahead of it. */
constexpr float kHalfSpace = 1.57079632679f;
constexpr uint32_t kByteBits = 8;
constexpr uint32_t kByteMask = 0xffu;
constexpr uint32_t kRedShift = 24;
constexpr uint32_t kGreenShift = 16;
constexpr uint32_t kBlueShift = 8;
/** A texture list entry with these flag bits is embedded in the file, or sampled without a filter.
 */
constexpr uint32_t kEmbeddedTexture = 0x10000000u;
constexpr uint32_t kNearestTexture = 0x20000000u;

/** The bounds checked bytes of a level file. Offsets count from its start, as on the disc. */
class Blob {
  public:
    explicit Blob(std::span<const uint8_t> bytes) : bytes_(bytes) {}

    uint32_t u8(uint64_t at) const {
        return *range(at, 1);
    }
    uint32_t u16(uint64_t at) const {
        const uint8_t *p = range(at, sizeof(uint16_t));
        return p[0] | static_cast<uint32_t>(p[1]) << kByteBits;
    }
    uint32_t u32(uint64_t at) const {
        range(at, sizeof(uint32_t));
        return u16(at) | u16(at + sizeof(uint16_t)) << (2 * kByteBits);
    }
    int32_t s32(uint64_t at) const {
        return static_cast<int32_t>(u32(at));
    }
    float f32(uint64_t at) const {
        const uint32_t bits = u32(at);
        float value = 0;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }
    MoTechVec3 vec3(uint64_t at) const {
        return {f32(at), f32(at + sizeof(float)), f32(at + 2 * sizeof(float))};
    }
    /** An offset stored in the file that must not be null. */
    uint32_t offset(uint64_t at) const {
        const uint32_t value = u32(at);
        if (value == 0) {
            throw Refused("level record holds a null offset");
        }
        return value;
    }
    uint64_t size() const {
        return bytes_.size();
    }

  private:
    const uint8_t *range(uint64_t at, uint64_t length) const {
        if (at > bytes_.size() || length > bytes_.size() - at) {
            throw Refused("level record lies past the end of the file");
        }
        return bytes_.data() + at;
    }

    std::span<const uint8_t> bytes_;
};

/** A position on the comparison grid. */
using Point = std::array<int32_t, kAxes>;

/** One triangle of a room with its grid corners and its unscaled normal. */
struct Triangle {
    std::array<MoTechVec3, kCorners> position{};
    std::array<std::array<float, 2>, kCorners> uv1{};
    std::array<MoTechVec3, kCorners> color{};
    std::array<float, kCorners> alpha{};
    std::array<Point, kCorners> grid{};
    std::array<int64_t, kAxes> normal{};
    uint32_t material = kNoMaterial;
    uint32_t flags = 0;
};

/** One entry of the texture list of a level: the texture number and how it is sampled. */
struct TextureEntry {
    uint32_t number = 0;
    uint32_t flags = 0;
};

/** What the decoding of one level gathers. */
struct Level {
    Blob file;
    std::vector<TextureEntry> textures;
    const std::set<uint32_t> &live_rooms;
    Scene scene;
    uint32_t triangles = 0;
};

/** The texture list of the level, in the order its chunks index it. */
std::vector<TextureEntry> read_textures(const Blob &file) {
    std::vector<TextureEntry> textures;
    for (uint64_t at = file.offset(kFileTextures); file.s32(at) >= 0; at += kTextureBytes) {
        if (textures.size() == kMaxTextures) {
            throw Refused("level texture list has no end");
        }
        const uint32_t bits = file.u32(at + kTextureFlags);
        if (bits & kEmbeddedTexture) {
            throw Refused("level texture is embedded in the level file");
        }
        const uint32_t flags = (file.u32(at + kTextureClampS) ? uint32_t{kClampS} : 0u) |
                               (file.u32(at + kTextureClampT) ? uint32_t{kClampT} : 0u) |
                               (bits & kNearestTexture ? uint32_t{kNearest} : 0u);
        textures.push_back({file.u32(at), flags});
    }
    return textures;
}

/** The grid step of a coordinate, which must be a number inside the world. */
int32_t grid_step(float value) {
    if (!(std::fabs(value) < static_cast<float>(kMaxCoordinate))) {
        throw Refused("level vertex lies outside the world");
    }
    return static_cast<int32_t>(std::floor(static_cast<double>(value) * kGrid + 0.5));
}

/** Fills the grid corners and the normal. False for a triangle without area, which strips use. */
bool place(Triangle &t) {
    for (uint32_t c = 0; c < kCorners; ++c) {
        t.grid[c] = {grid_step(t.position[c].x), grid_step(t.position[c].y),
                     grid_step(t.position[c].z)};
    }
    std::array<int64_t, kAxes> u{}, v{};
    for (uint32_t a = 0; a < kAxes; ++a) {
        u[a] = static_cast<int64_t>(t.grid[1][a]) - t.grid[0][a];
        v[a] = static_cast<int64_t>(t.grid[2][a]) - t.grid[0][a];
    }
    for (uint32_t a = 0; a < kAxes; ++a) {
        const uint32_t b = (a + 1) % kAxes, c = (a + 2) % kAxes;
        t.normal[a] = u[b] * v[c] - u[c] * v[b];
    }
    return t.normal != std::array<int64_t, kAxes>{};
}

/** One strip: where its vertices start, how many there are and which way it first winds. */
struct Strip {
    uint64_t vertices = 0;
    uint64_t coords = 0;
    uint64_t colors = 0;
    uint32_t count = 0;
    uint32_t flip = 0;
};

/** The albedo coordinate of one vertex, the first two floats of its texture record. The PS2 has no
 *  infinity or NaN, so a few vertices of the disc hold its largest numbers, which a host reads as
 *  one of the two. Such a value places no texel and reads as 0. */
std::array<float, 2> read_uv1(const Blob &file, uint64_t at) {
    std::array<float, 2> uv{file.f32(at), file.f32(at + sizeof(float))};
    for (float &value : uv) {
        value = std::isfinite(value) ? value : 0.0f;
    }
    return uv;
}

/** The color of one vertex, a byte each of red, green, blue and alpha. */
Painted read_color(const Blob &file, uint64_t at) {
    const auto channel = [&file, at](uint32_t c) {
        return static_cast<float>(file.u8(at + c)) * kVertexScale;
    };
    return {{channel(0), channel(1), channel(2)}, channel(kAlphaAt)};
}

/** Adds the triangles of one strip, wound as the collision builder of the game winds them. */
void add_strip(Level &level, const Strip &strip, const Triangle &proto,
               std::vector<Triangle> &out) {
    uint32_t flip = strip.flip;
    for (uint32_t i = 0; i + 2 < strip.count; ++i, flip ^= 1u) {
        if (++level.triangles > kMaxTriangles) {
            throw Refused("level holds too many triangles");
        }
        const std::array<uint32_t, kCorners> corner{i, i + 1 + flip, i + 2 - flip};
        Triangle t = proto;
        for (uint32_t c = 0; c < kCorners; ++c) {
            t.position[c] = level.file.vec3(strip.vertices + uint64_t{corner[c]} * kVertexBytes);
            t.uv1[c] = read_uv1(level.file, strip.coords + uint64_t{corner[c]} * kCoordBytes);
            const Painted painted =
                read_color(level.file, strip.colors + uint64_t{corner[c]} * kColorBytes);
            t.color[c] = painted.color;
            t.alpha[c] = painted.alpha;
        }
        if (place(t)) {
            out.push_back(t);
        }
    }
}

/** Adds the triangles of the strips of one chunk. */
void add_chunk(Level &level, uint64_t chunk, uint64_t geometry, uint32_t flags,
               std::vector<Triangle> &out) {
    const Blob &file = level.file;
    const int32_t texture = file.s32(chunk + kChunkTexture);
    Triangle proto;
    proto.flags = flags;
    if (file.s32(chunk + kChunkFormat) == kReflectiveFormat) {
        proto.material = kReflectionMaterial;
    } else if (texture >= 0) {
        if (static_cast<size_t>(texture) >= level.textures.size()) {
            throw Refused("level chunk names a texture past the list");
        }
        const TextureEntry &entry = level.textures[static_cast<size_t>(texture)];
        proto.material = entry.number;
        // The game loads a number once, so the first entry that is drawn decides its sampling.
        level.scene.materials.try_emplace(entry.number, entry.flags);
    }
    const uint32_t packets = file.u32(chunk + kChunkPackets);
    const uint32_t total = file.u32(chunk + kChunkVertices);
    uint64_t packet = file.offset(geometry + kGeometryPackets) +
                      uint64_t{file.u32(chunk + kChunkFirstPacket)} * kPacketBytes;
    uint64_t vertices = file.offset(geometry + kGeometryPositions) +
                        uint64_t{file.u32(chunk + kChunkStart)} * kVertexBytes;
    uint64_t coords = file.offset(geometry + kGeometryCoords) +
                      uint64_t{file.u32(chunk + kChunkStart)} * kCoordBytes;
    uint64_t colors = file.offset(geometry + kGeometryColors) +
                      uint64_t{file.u32(chunk + kChunkStart)} * kColorBytes;
    uint64_t used = 0;
    for (uint32_t i = 0;; ++i, packet += kPacketBytes) {
        if (i == packets) {
            throw Refused("level strip has no end inside its chunk");
        }
        const uint32_t head = file.u32(packet);
        const uint32_t count = head & kStripCountMask;
        used += count;
        if (used > total) {
            throw Refused("level strip is longer than its chunk");
        }
        const uint32_t flip = (head >> kStripFlipBit) & 1u;
        add_strip(level, {vertices, coords, colors, count, flip}, proto, out);
        vertices += uint64_t{count} * kVertexBytes;
        coords += uint64_t{count} * kCoordBytes;
        colors += uint64_t{count} * kColorBytes;
        if (head & kStripEnd) {
            return;
        }
    }
}

/** Adds the triangles of both geometry sets of one part. */
void add_part(Level &level, uint64_t part, std::vector<Triangle> &out) {
    for (uint32_t set = 0; set < kGeometrySets; ++set) {
        uint64_t chunk = level.file.u32(part + kPartChunks + set * sizeof(uint32_t));
        if (chunk == 0) {
            continue;
        }
        const uint64_t geometry = part + kPartGeometry + uint64_t{set} * kGeometryBytes;
        const uint32_t flags = set == 0 ? static_cast<uint32_t>(MOTECH_SURFACE_DEFAULT)
                                        : static_cast<uint32_t>(MOTECH_SURFACE_RECEIVE_SHADOW);
        for (; level.file.s32(chunk + kChunkFormat) >= 0; chunk += kChunkBytes) {
            add_chunk(level, chunk, geometry, flags, out);
        }
    }
}

/** The MoTech light of one light record. */
MoTechLight read_light(const Blob &file, uint64_t at) {
    if (at + kLightBytes > file.size()) {
        throw Refused("level light lies past the end of the file");
    }
    MoTechLight light{};
    const bool directional = file.u16(at + kLightDirectional) != 0;
    light.type = directional ? MOTECH_LIGHT_SPOT : MOTECH_LIGHT_POINT;
    light.position = file.vec3(at + kLightPosition);
    if (directional) {
        light.direction = file.vec3(at + kLightDirection);
        light.inner_cone = kHalfSpace;
        light.outer_cone = kHalfSpace;
    }
    const uint32_t colour = file.u32(at + kLightColour);
    light.color = {static_cast<float>((colour >> kRedShift) & kByteMask) * kColourScale,
                   static_cast<float>((colour >> kGreenShift) & kByteMask) * kColourScale,
                   static_cast<float>((colour >> kBlueShift) & kByteMask) * kColourScale};
    // Every lamp of the disc has a brightness byte of 0, which the game fills while it draws the
    // room, so derive_light sets the intensity.
    light.intensity = 0;
    light.attenuation = {1.0f, 0.0f, 0.0f, kLightRange};
    if (!motech_light_valid(&light)) {
        throw Refused("level light holds an unusable value");
    }
    return light;
}

/** Adds the lights of one part while the level has room for them. */
void add_lights(Level &level, uint64_t part, uint32_t room) {
    const auto count = static_cast<int8_t>(level.file.u8(part + kPartLightCount));
    if (count <= 0) {
        return;
    }
    uint64_t at = level.file.offset(part + kPartLights);
    for (int i = 0; i < count; ++i, at += kLightBytes) {
        if (level.scene.lights.size() == kMaxLevelLights) {
            ++level.scene.dropped_lights;
            continue;
        }
        const uint32_t group = level.live_rooms.contains(room) ? room : 0;
        level.scene.lights.push_back({read_light(level.file, at), group});
    }
}

/** The axis along which a normal is longest. The first such axis wins. */
uint32_t dominant_axis(const Triangle &t) {
    uint32_t axis = 0;
    for (uint32_t a = 1; a < kAxes; ++a) {
        if (std::llabs(t.normal[a]) > std::llabs(t.normal[axis])) {
            axis = a;
        }
    }
    return axis;
}

/** True when the triangle faces the way of the seed and lies in its plane. */
bool same_plane(const Triangle &seed, const Triangle &t, uint32_t axis) {
    if (t.normal[axis] == 0 || (t.normal[axis] > 0) != (seed.normal[axis] > 0)) {
        return false;
    }
    const int64_t slack = kPlaneSlack * std::llabs(seed.normal[axis]);
    for (const Point &p : t.grid) {
        int64_t off = 0;
        for (uint32_t a = 0; a < kAxes; ++a) {
            off += seed.normal[a] * (static_cast<int64_t>(p[a]) - seed.grid[0][a]);
        }
        if (std::llabs(off) > slack) {
            return false;
        }
    }
    return true;
}

/** True when an edge of one triangle has both on separate sides, seen along the axis. */
bool edge_separates(const Triangle &edges, const Triangle &other, uint32_t axis) {
    const uint32_t u = (axis + 1) % kAxes, v = (axis + 2) % kAxes;
    for (uint32_t c = 0; c < kCorners; ++c) {
        const Point &from = edges.grid[c];
        const Point &to = edges.grid[(c + 1) % kCorners];
        const int64_t nx = static_cast<int64_t>(from[v]) - to[v];
        const int64_t ny = static_cast<int64_t>(to[u]) - from[u];
        const auto span = [&](const Triangle &t) {
            std::array<int64_t, kCorners> at{};
            for (uint32_t i = 0; i < kCorners; ++i) {
                at[i] = nx * t.grid[i][u] + ny * t.grid[i][v];
            }
            const auto [low, high] = std::minmax_element(at.begin(), at.end());
            return std::pair{*low, *high};
        };
        const auto a = span(edges), b = span(other);
        if (a.second <= b.first || b.second <= a.first) {
            return true;
        }
    }
    return false;
}

/** True when the triangle may join a surface of one plane without covering any of it. */
bool fits(const std::vector<Triangle> &all, const std::vector<uint32_t> &members,
          const Triangle &t) {
    const Triangle &seed = all[members.front()];
    const uint32_t axis = dominant_axis(seed);
    const bool like = t.material == seed.material && t.flags == seed.flags;
    if (!like || members.size() == kMaxSurfaceTriangles || !same_plane(seed, t, axis)) {
        return false;
    }
    return std::all_of(members.begin(), members.end(), [&](uint32_t m) {
        return edge_separates(all[m], t, axis) || edge_separates(t, all[m], axis);
    });
}

/** The two grid points of an edge in a fixed order. */
using Edge = std::pair<Point, Point>;

/** The edge of a triangle after a corner. */
Edge edge_of(const Triangle &t, uint32_t corner) {
    return std::minmax(t.grid[corner], t.grid[(corner + 1) % kCorners]);
}

/** Gathers the surface that starts at a seed, walking shared edges in triangle order. */
std::vector<uint32_t> grow(const std::vector<Triangle> &all,
                           const std::map<Edge, std::vector<uint32_t>> &edges,
                           std::vector<bool> &taken, uint32_t seed) {
    std::vector<uint32_t> members{seed};
    taken[seed] = true;
    for (size_t next = 0; next < members.size(); ++next) {
        for (uint32_t c = 0; c < kCorners; ++c) {
            for (const uint32_t other : edges.at(edge_of(all[members[next]], c))) {
                if (!taken[other] && fits(all, members, all[other])) {
                    taken[other] = true;
                    members.push_back(other);
                }
            }
        }
    }
    return members;
}

/** The unit normal of a triangle. */
MoTechVec3 unit_normal(const Triangle &t) {
    const auto x = static_cast<double>(t.normal[0]), y = static_cast<double>(t.normal[1]),
               z = static_cast<double>(t.normal[2]);
    const double length = std::sqrt(x * x + y * y + z * z);
    return {static_cast<float>(x / length), static_cast<float>(y / length),
            static_cast<float>(z / length)};
}

/** Projects the surface along its plane's longest axis and maps its bounds to 0 to 1. */
void unwrap(Surface &surface, const std::vector<Point> &points, uint32_t axis) {
    for (uint32_t side = 0; side < 2; ++side) {
        const uint32_t a = (axis + 1 + side) % kAxes;
        const auto [low, high] =
            std::minmax_element(points.begin(), points.end(),
                                [a](const Point &l, const Point &r) { return l[a] < r[a]; });
        const int32_t base = (*low)[a];
        const auto extent = static_cast<float>((*high)[a] - base);
        for (size_t i = 0; i < points.size(); ++i) {
            surface.vertices[i].uv2[side] = static_cast<float>(points[i][a] - base) / extent;
        }
    }
}

/** A corner of a surface: its grid point and the bits of its uv1 and its alpha. Two corners that
 *  cover what lies under them differently are two. */
using Corner = std::pair<Point, std::array<uint32_t, kCornerValues>>;

/** The corners of a surface found so far, by what tells them apart. */
struct Corners {
    std::map<Corner, uint32_t> index;
    std::vector<Point> points;
};

/** Adds the corners of one triangle to a surface. */
void add_corners(Surface &surface, Corners &corners, const Triangle &t, const MoTechVec3 &normal) {
    for (uint32_t c = 0; c < kCorners; ++c) {
        const std::array<float, 2> uv1 = t.uv1[c];
        const Corner key{t.grid[c],
                         {std::bit_cast<uint32_t>(uv1[0]), std::bit_cast<uint32_t>(uv1[1]),
                          std::bit_cast<uint32_t>(t.alpha[c])}};
        const auto [at, added] =
            corners.index.try_emplace(key, static_cast<uint32_t>(corners.points.size()));
        if (added) {
            corners.points.push_back(t.grid[c]);
            surface.vertices.push_back({t.position[c], normal, {uv1[0], uv1[1]}, {0, 0}});
            surface.colors.push_back(t.color[c]);
            surface.alphas.push_back(t.alpha[c]);
        }
        surface.indices.push_back(at->second);
    }
}

/** Builds one surface from its triangles, sharing the corners that meet on the grid. */
Surface build(const std::vector<Triangle> &all, const std::vector<uint32_t> &members) {
    const Triangle &seed = all[members.front()];
    Surface surface;
    surface.material = seed.material;
    surface.flags = seed.flags;
    const MoTechVec3 normal = unit_normal(seed);
    Corners corners;
    for (const uint32_t m : members) {
        add_corners(surface, corners, all[m], normal);
    }
    unwrap(surface, corners.points, dominant_axis(seed));
    return surface;
}

/** Splits the triangles of a room into surfaces and adds them in the order of their seeds. */
void add_surfaces(Level &level, const std::vector<Triangle> &all, uint32_t room) {
    std::map<Edge, std::vector<uint32_t>> edges;
    for (uint32_t i = 0; i < all.size(); ++i) {
        for (uint32_t c = 0; c < kCorners; ++c) {
            edges[edge_of(all[i], c)].push_back(i);
        }
    }
    std::vector<bool> taken(all.size());
    uint32_t id = 0;
    for (uint32_t seed = 0; seed < all.size(); ++seed) {
        if (taken[seed]) {
            continue;
        }
        if (level.scene.surfaces.size() == MOTECH_LIGHT_SCENE_MAX_SURFACES) {
            throw Refused("level holds too many surfaces");
        }
        Surface surface = build(all, grow(all, edges, taken, seed));
        surface.room = room;
        surface.surface = id++;
        level.scene.surfaces.push_back(std::move(surface));
    }
}

/** Adds the surfaces and lights of one room from its model, whose parts precede its header. */
void add_room(Level &level, uint64_t model, uint32_t room) {
    const uint32_t parts = level.file.u32(model);
    if (parts > kMaxParts || uint64_t{parts} * kPartBytes > model) {
        throw Refused("level room holds too many parts");
    }
    std::vector<Triangle> triangles;
    for (uint64_t part = model - uint64_t{parts} * kPartBytes; part < model; part += kPartBytes) {
        add_lights(level, part, room);
        add_part(level, part, triangles);
    }
    add_surfaces(level, triangles, room);
}

} // namespace

Scene decode(std::span<const uint8_t> file, const std::set<uint32_t> &live_rooms) {
    Level level{Blob(file), {}, live_rooms, {}};
    level.textures = read_textures(level.file);
    const uint64_t rooms = level.file.offset(kFileRooms);
    for (uint32_t room = 1;; ++room) {
        const uint32_t model = level.file.u32(rooms + uint64_t{room} * kRoomBytes);
        if (model == 0) {
            derive_light(level.scene);
            return std::move(level.scene);
        }
        if (room > kMaxRooms) {
            throw Refused("level room table has no end");
        }
        add_room(level, model, room);
    }
}

std::vector<MoTechLightSurface> surfaces_of(const Scene &scene) {
    std::vector<MoTechLightSurface> surfaces;
    surfaces.reserve(scene.surfaces.size());
    for (const Surface &s : scene.surfaces) {
        surfaces.push_back(
            {s.room, s.surface, s.material, s.flags, static_cast<uint32_t>(s.vertices.size()),
             static_cast<uint32_t>(s.indices.size()), s.vertices.data(), s.indices.data()});
    }
    return surfaces;
}

std::vector<uint8_t> encode(const Scene &scene, MoTechLightFileFormat format) {
    const std::vector<MoTechLightSurface> surfaces = surfaces_of(scene);
    const MoTechLightScene view{surfaces.data(), scene.lights.data(),
                                static_cast<uint32_t>(surfaces.size()),
                                static_cast<uint32_t>(scene.lights.size())};
    size_t size = 0;
    if (motech_light_scene_write(&view, format, nullptr, 0, &size) != MOTECH_OK) {
        throw Refused("level does not fit a light scene");
    }
    std::vector<uint8_t> bytes(size);
    if (motech_light_scene_write(&view, format, bytes.data(), bytes.size(), &size) != MOTECH_OK) {
        throw Refused("level does not fit a light scene");
    }
    return bytes;
}

} // namespace df::level
