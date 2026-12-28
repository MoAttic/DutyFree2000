// SPDX-License-Identifier: GPL-3.0-or-later
/** The world space draw path of Baked and Dynamic lighting, beside the screen space vertices of the
 *  GS path. It turns the light scene of a level into world space meshes that keep their room and
 *  the place of their uv2 in the lightmaps, and submits them as native mesh draws. Nothing in the
 *  game calls it yet. The device draws one texture and vertex colors, so live lights are worked out
 *  at the vertices, surfaces show their light without their own texture and no shadow is cast. */
#pragma once
#include "r_lighting.h"
#include "r_native.h"

namespace dfs::renderer {
/** One surface of a room. */
struct RoomSurface {
    uint32_t room;
    MeshHandle mesh;                /**< World positions, uv2 placed in its lightmap, white. */
    MaterialHandle lightmap;        /**< kNoMaterial for a surface that no lightmap binds. */
    std::vector<MoTechVec3> points; /**< The position of each vertex of the mesh. */
    std::vector<MoTechVec3> normals;
};

/** The geometry of one level. Its handles are dead after registry_clear. */
struct RoomWorld {
    std::vector<RoomSurface> surfaces;
    MaterialHandle flat = kNoMaterial;  /**< Untextured, for the light of the vertices alone. */
    MaterialHandle added = kNoMaterial; /**< Untextured, adds light over a lightmap. */
};

/** What one view shows. */
struct RoomView {
    float view_projection[sys::kMatrixFloats]; /**< As MeshDraw takes it. */
    std::span<const uint32_t> rooms;           /**< The rooms that are seen. */
};

/** How a view is lit in this frame. */
struct RoomLighting {
    const LightLevel &level;
    LightChoice choice;
    LightFrameInput input;
};

/** Registers the surfaces and lightmaps of a level. Returns why it cannot, empty when done, and
 *  leaves out alone then. */
std::string build_room_world(const LightLevel &level, RoomWorld &out);

/** Submits the draws of one view in Baked or Dynamic lighting and appends their ids, which the
 *  caller draws in order. Baked draws the lightmap and adds the live lights over it, Dynamic lights
 *  every vertex. Authentic is refused: it is the PS2 vertex lighting of the GS path. Returns why it
 *  cannot, empty when done, and leaves ids alone then. */
std::string submit_rooms(const RoomWorld &world, const RoomLighting &lighting, const RoomView &view,
                         std::vector<uint64_t> &ids);
} // namespace dfs::renderer
