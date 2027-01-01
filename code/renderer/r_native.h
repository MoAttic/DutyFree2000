// SPDX-License-Identifier: GPL-3.0-or-later
/** The native renderer seam, Quake 3 style. Textures and materials register once, draws are
 *  submitted every frame and drawn in order with what the guest draws. Nothing here has a fixed
 *  count: storage grows with use. Handles stay valid until registry_clear. Thread safe. */
#pragma once
#include "sys/sys_interp.h"
#include "sys/sys_overlay.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace dfs::renderer {
/** Names a registered texture. */
using TextureHandle = uint32_t;
/** Names a registered material. */
using MaterialHandle = uint32_t;
inline constexpr TextureHandle kNoTexture = UINT32_MAX;
inline constexpr MaterialHandle kNoMaterial = UINT32_MAX;

/** An image the registry owns: 0xAABBGGRR texels with row 0 on top. */
struct Texture {
    uint32_t width = 0, height = 0;
    std::vector<uint32_t> texels; // 0xAABBGGRR, row 0 on top
};

/** How a draw combines with what is already on screen. */
enum class Blend : uint8_t { Opaque, Alpha, Add };
/** How a texture is sampled between texels. */
enum class Filter : uint8_t { Nearest, Linear };
/** How a texture is sampled outside its edges. */
enum class Wrap : uint8_t { Clamp, Repeat };

/** Everything a draw needs besides its geometry: texture, blend, filter, wrap and depth use. */
struct MaterialDef {
    TextureHandle texture = kNoTexture; // kNoTexture draws untextured
    Blend blend = Blend::Opaque;
    Filter filter = Filter::Nearest;
    Wrap wrap = Wrap::Clamp;
    bool depth_test = false;
    bool depth_write = false;
    /** How v is sampled outside its edges. Empty takes wrap. */
    std::optional<Wrap> wrap_v{};
    /** A second texture that multiplies the color, read at u2 and v2. kNoTexture for none. It is
     *  sampled linearly and clamped. */
    TextureHandle lightmap = kNoTexture;
    /** Drops the texels of no alpha in an opaque draw, as a fence or a grate has them. An added
     * draw then adds its whole color wherever a texel has any alpha, as light on such a surface
     * does. */
    bool cutout = false;
    /** Compares every field. */
    bool operator==(const MaterialDef &) const = default;
};

/** Copies the texels. Equal size and content register once: a 64 bit content hash finds the first
 *  handle and a byte compare confirms it. kNoTexture for an empty size or a texel count that does
 *  not match. */
TextureHandle register_texture(uint32_t width, uint32_t height, std::span<const uint32_t> texels);
/** Looks up a texture by handle, null for a handle that is not registered. */
const Texture *texture(TextureHandle handle);
/** Equal definitions register once. kNoMaterial when the texture handle is not registered. */
MaterialHandle register_material(const MaterialDef &def);
/** Looks up a material by handle, null for a handle that is not registered. */
const MaterialDef *material(MaterialHandle handle);
/** Counts the registered textures. */
size_t texture_count();
/** Counts the registered materials. */
size_t material_count();
/** Drops every texture, material, mesh and draw. Handles from before are dead. */
void registry_clear();
/** Reads the epoch, which starts at 1 and grows by one at each registry_clear. A cache of what a
 *  handle drew keys on epoch and handle, so a handle from before a clear never matches a new
 *  texture. */
uint64_t registry_epoch();

/** A 2D quad for UI and fonts in a design space with the origin at the top left. Source is in
 *  texels of the material's texture and ignored when it has none. */
struct Quad {
    float x = 0, y = 0, width = 0, height = 0;
    float src_x = 0, src_y = 0, src_width = 0, src_height = 0;
    float color[sys::kColorChannels] = {1, 1, 1, 1};
};

/** A world vertex: position, texture coordinate in 0 to 1 of the material's texture, color and the
 *  coordinate in 0 to 1 of its lightmap. */
struct Vertex {
    float x = 0, y = 0, z = 0;
    float u = 0, v = 0;
    float r = 1, g = 1, b = 1, a = 1;
    float u2 = 0, v2 = 0;
};
/** How many floats one world vertex holds: position, texture coordinates and color. */
inline constexpr size_t kVertexFloats = 11;
static_assert(sizeof(Vertex) == kVertexFloats * sizeof(float), "Vertex is compared as bytes");

/** Names a registered mesh. */
using MeshHandle = uint32_t;
inline constexpr MeshHandle kNoMesh = UINT32_MAX;

/** Triangle geometry the registry owns. */
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices; // empty: the vertices are a plain triangle list
};

/** Triangles of vertices with an optional index list. Equal vertices and indices register once: a
 *  64 bit content hash finds the first handle and a byte compare confirms it. kNoMesh for no
 *  vertices, a count that is not a multiple of 3, or an index past the vertices. */
MeshHandle register_mesh(std::span<const Vertex> vertices, std::span<const uint32_t> indices = {});
/** Looks up a mesh by handle, null for a handle that is not registered. */
const Mesh *mesh(MeshHandle handle);
/** Counts the registered meshes. */
size_t mesh_count();

/** How many floats one color of red, green and blue holds. */
inline constexpr size_t kRgbFloats = 3;
/** A color of red, green and blue, 1 being full. */
using Rgb = std::array<float, kRgbFloats>;

/** Which faces are dropped. Front faces wind counter clockwise in clip space seen with y up. */
enum class Cull : uint8_t { None, Back, Front };

/** The depth a guest gives a point: z = near_z - span * (clip z / clip w), in units of its depth
 *  buffer. */
struct GuestDepth {
    float near_z, span;
};

/** One mesh draw. Matrices are 16 floats, row major, for row vectors: clip = [x y z 1] * model *
 *  view_projection, the layout `sys::view_from_pose` writes. Clip depth runs 0 at the near plane to
 *  w at the far plane. The draw uses the material's texture, blend and depth flags. Depth is tested
 *  and written the way the guest does: a nearer pixel has the larger Z. */
struct MeshDraw {
    MeshHandle mesh = kNoMesh;
    MaterialHandle material = kNoMaterial;
    float model[sys::kMatrixFloats] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float view_projection[sys::kMatrixFloats] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Cull cull = Cull::Back;
    /** What the color and the alpha of every vertex of this draw are multiplied by. A color that
     *  changes every frame is this one color, so the vertices of the mesh stay as registered. */
    std::array<float, sys::kColorChannels> tint{1, 1, 1, 1};
    /** The range of the indices of the mesh that this draws, a whole number of triangles. An
     *  index_count of 0 draws the whole mesh, and first_index is 0 then. */
    uint32_t first_index = 0, index_count = 0;
    /** The mesh stays on the device, is uploaded once and is placed by a matrix and the tint. The
     *  device culls no face, so cull MUST be Cull::None then. */
    bool resident = false;
    /** Stores the depth the guest would, so native and guest geometry hide each other. Empty stores
     *  the depth of the clip space. */
    std::optional<GuestDepth> guest_depth{};
    /** The view that view_projection was built on and its camera tick. A present between two ticks
     *  draws the mesh again from a later view. Empty keeps the mesh as it was drawn. */
    std::optional<sys::TickView> tick_view{};
};

/** How the guest saw the world it draws from here on: the view of a camera tick, the matrix it
 * built on that, as MeshDraw takes it, and the planes of its projection. */
struct WorldMark {
    sys::TickView tick_view;
    float view_projection[sys::kMatrixFloats]{};
    float near_plane = 0, far_plane = 0;
};

/** What a submitted draw holds. A mark draws nothing. It says how the guest draws after it were
 *  seen, or that they stand still on the screen. */
enum class DrawKind : uint8_t { Quads, Mesh, Mark };

/** One submitted draw: its id and its quads with their material, its mesh draws or its mark. */
struct NativeDraw {
    uint64_t id = 0;
    DrawKind kind = DrawKind::Quads;
    MaterialHandle material = kNoMaterial;
    float ref_width = 0, ref_height = 0;
    std::vector<Quad> quads;
    std::vector<MeshDraw> meshes;   // set when kind is Mesh, drawn in order
    std::optional<WorldMark> world; // of a mark, empty when what follows stands still
};

/** Copies the quads into an owned draw and returns its id, which grows by one per draw and is never
 *  0. Returns 0 for an unknown material, no quads, or a design space with no area. */
uint64_t submit_quads(std::span<const Quad> quads, MaterialHandle material, float ref_width,
                      float ref_height);
/** Records a mesh draw with the same id counter as submit_quads, so the two interleave and
 *  release_draws_before frees both. Returns 0 for an unregistered mesh or material, or a range that
 *  is not whole triangles of the indices of the mesh. */
uint64_t submit_mesh(const MeshDraw &draw);
/** Records mesh draws that one id stands for. Returns 0 for none, or when submit_mesh would refuse
 *  one of them, and records nothing then. */
uint64_t submit_meshes(std::vector<MeshDraw> draws);
/** The top bit of a draw name, which no draw id has. */
inline constexpr uint32_t kDrawNameShift = 63;
inline constexpr uint64_t kDrawNameBit = uint64_t{1} << kDrawNameShift;
/** Gives a kept draw a name that its caller works out from the game alone, so the name may be
 *  written where every machine of a match must hold the same, which an id of this process may not.
 *  The name MUST have kDrawNameBit set. A later draw of the name takes its place. share_draw and
 *  draw take the name as they take an id. Returns the name, or 0 for the id 0. */
uint64_t name_draw(uint64_t name, uint64_t id);
/** Records a mark with the same id counter. Empty says that what follows stands still. */
uint64_t submit_mark(const std::optional<WorldMark> &world);
/** Looks up a kept draw by id, null for a released or unknown id. */
const NativeDraw *draw(uint64_t id);
/** Looks up a kept draw by id and shares it, so it outlives its release. */
std::shared_ptr<const NativeDraw> share_draw(uint64_t id);
/** Reads the id the next draw will take. A caller keeps it as a mark and releases older draws a
 *  frame or two later. */
uint64_t next_draw_id();
/** Frees every draw of a kind with an id below mark. A replay that names a released id draws
 *  nothing. The kinds live by different clocks, so one never frees another. */
void release_draws_before(uint64_t mark, DrawKind kind);
/** Counts the draws still kept. */
size_t draw_count();
} // namespace dfs::renderer
