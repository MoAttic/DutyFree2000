// SPDX-License-Identifier: GPL-3.0-or-later
/** The world space draw path of Baked and Dynamic lighting, beside the screen space vertices of the
 *  GS path. It turns the light scene of a level into world space meshes, one for each room, pass
 * and material, and submits those of one room as one native draw that the guest packet stream
 * names. Every vertex has a target, the color that the artists of the disc painted on it. What the
 * lights of the mode send there comes off the target, and the rest is the ambient light of that
 * vertex. Where they send more than was painted, they are dimmed to it, so a dark wall and a
 * painted shadow stay dark. Baked draws the albedo under the ambient light and the live lights, and
 * adds the albedo times the lightmap over it. Dynamic draws the live lights over the painted light.
 * An environment mapped surface is left out, since the game goes on drawing it itself.
 * No character shadow is cast and no fog is drawn. */
#pragma once
#include "r_lighting.h"
#include "r_native.h"

namespace dfs::renderer {
/** The passes of a room, as the guest draws them. */
inline constexpr uint32_t kOpaquePass = 0, kTranslucentPass = 1;

/** The dimmed light of one group on each vertex of a mesh, at the full color of its room. */
struct LiveLight {
    uint32_t group;
    std::vector<Rgb> colors;
};

/** The surfaces of one room that share a pass, a texture and a lightmap. */
struct RoomMesh {
    uint32_t room, pass;
    MeshHandle mesh;                     /**< World positions with uv1 and uv2. */
    MaterialHandle lit = kNoMaterial;    /**< The albedo times the lightmap, added, or none. */
    MaterialHandle albedo = kNoMaterial; /**< The albedo times the color of a vertex. */
    std::vector<Rgb> ambient{};          /**< The painted light that no light of the mode sends. */
    std::vector<Rgb> dimmed{};           /**< The share of the lightmap that each vertex lets by. */
    std::vector<LiveLight> live{};       /**< The lights that stay live in every mode. */
};

/** The geometry of one level. Its handles are dead after registry_clear. */
struct RoomWorld {
    std::vector<RoomMesh> meshes;
};

/** How one view is drawn. */
struct RoomFrame {
    float view_projection[sys::kMatrixFloats] = {}; /**< As MeshDraw takes it. */
    std::optional<sys::TickView> tick_view;         /**< As MeshDraw takes it. */
    std::vector<RoomScale> rooms; /**< The animated color of each room. A room not named is full. */
};

/** Registers the surfaces, textures and lightmaps of a level as Baked or Dynamic draws them.
 * Returns why it cannot, empty when done, and leaves out alone then. */
std::string build_room_world(const LightLevel &level, int mode, RoomWorld &out);

/** Submits one pass of one room as one native draw and returns its id. Zero for a room that has
 *  nothing in that pass, or whose geometry is no longer registered. */
uint64_t submit_room(const RoomWorld &world, const RoomFrame &frame, uint32_t room, uint32_t pass);

/** The rooms the host draws in place of the guest, over the ticks of a game. One thread uses it. */
class RoomPath {
  public:
    /** Starts a tick: frees the draws of three ticks ago and says whether the host draws the rooms
     *  of this level under this choice. The level is read when it or the choice changes. why is set
     * to the reason once, when a level cannot be drawn, and is empty otherwise. */
    bool take(const LightChoice &choice, uint32_t level, const LightFiles &files, std::string &why);
    /** Takes the camera, its tick and the room colors of the view that is drawn next. */
    void view(std::span<const float, sys::kMatrixFloats> view_projection,
              const std::optional<sys::TickView> &tick_view, std::vector<RoomScale> rooms);
    /** The id of the draw of one pass of one room, zero for none. */
    uint64_t draw(uint32_t room, uint32_t pass) const;

  private:
    /** What the world was built from. */
    struct Built {
        uint32_t level;
        int mode;
        uint64_t epoch;
        bool operator==(const Built &) const = default;
    };
    std::optional<Built> built_;
    bool ready_ = false;
    RoomWorld world_;
    RoomFrame frame_;
    std::array<uint64_t, 2> marks_{};
};
} // namespace dfs::renderer
