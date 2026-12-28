// SPDX-License-Identifier: GPL-3.0-or-later
/** The world space draw path of Baked and Dynamic lighting, beside the screen space vertices of the
 *  GS path. It turns the light scene of a level into world space meshes, one for each room, pass
 * and material, and submits those of one room as one native draw that the guest packet stream
 * names. Baked draws the albedo times the lightmap and adds the ambient light of the room and the
 * live lights over it. Dynamic lights every vertex. Lamps that never change are worked out once,
 * when the level is built. No shadow is cast and no fog is drawn. */
#pragma once
#include "r_lighting.h"
#include "r_native.h"

namespace dfs::renderer {
/** The passes of a room, as the guest draws them. */
inline constexpr uint32_t kOpaquePass = 0, kTranslucentPass = 1;

/** The light of one group on each vertex of a mesh, at the full color of its room. */
struct LiveLight {
    uint32_t group;
    std::vector<Rgb> colors;
};

/** The surfaces of one room that share a pass, a texture and a lightmap. */
struct RoomMesh {
    uint32_t room, pass;
    MeshHandle mesh;                     /**< World positions with uv1 and uv2. */
    MaterialHandle lit = kNoMaterial;    /**< The albedo times the lightmap, or none. */
    MaterialHandle albedo = kNoMaterial; /**< The albedo times the color of a vertex. */
    MaterialHandle added = kNoMaterial;  /**< The albedo times a color, added over lit. */
    Rgb ambient{};                       /**< The light of the room that no lamp explains. */
    std::vector<Rgb> fixed{};            /**< That light and the lamps that the bake holds. */
    std::vector<LiveLight> live{};       /**< The lights that stay live in every mode. */
};

/** The geometry of one level. Its handles are dead after registry_clear. */
struct RoomWorld {
    std::vector<RoomMesh> meshes;
};

/** How one view is drawn. */
struct RoomFrame {
    int mode = MOTECH_LIGHT_BACKEND_BAKED;          /**< Baked or Dynamic. */
    float view_projection[sys::kMatrixFloats] = {}; /**< As MeshDraw takes it. */
    std::optional<sys::TickView> tick_view;         /**< As MeshDraw takes it. */
    std::vector<RoomScale> rooms; /**< The animated color of each room. A room not named is full. */
};

/** Registers the surfaces, textures and lightmaps of a level. Returns why it cannot, empty when
 *  done, and leaves out alone then. */
std::string build_room_world(const LightLevel &level, RoomWorld &out);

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
