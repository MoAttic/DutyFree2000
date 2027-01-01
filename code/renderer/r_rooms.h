// SPDX-License-Identifier: GPL-3.0-or-later
/** The world space draw path of the rooms, beside the screen space vertices of the GS path. It
 *  turns the light scene of a level into a MoTech World, uploaded once at load, and submits the
 *  chunks of one room and pass as one native draw that the guest packet stream names. Each light
 *  that stays live is a pass of its own over the same surfaces, so the animated light of a room is
 *  one color of a draw and no vertex changes after the load. Every vertex has a target, the color
 *  that the artists of the disc painted on it. What the lights of the mode send there comes off the
 *  target, and the rest is the ambient light of that vertex. Where they send more than was painted,
 *  they are dimmed to it, so a dark wall and a painted shadow stay dark. Baked draws the albedo
 *  under the ambient light and the live lights, and adds the albedo times the lightmap over it.
 *  Dynamic draws the live lights over the painted light. Authentic draws the albedo under the
 *  painted light alone and tints a room as the game does. An environment mapped surface is left
 *  out, since the game goes on drawing it itself. No character shadow is cast and no fog is drawn,
 *  so rooms_take leaves the Authentic rooms of a fogged level to the game. */
#pragma once
#include "r_lighting.h"
#include "r_native.h"

namespace dfs::renderer {
/** The passes of a room, as the guest draws them. */
inline constexpr uint32_t kOpaquePass = 0, kTranslucentPass = 1;

/** The loaded World of a level and what each of its chunks is drawn with. */
struct RoomGeometry;

/** The geometry of one level, null before a build. Its handles are dead after registry_clear. */
struct RoomWorld {
    std::shared_ptr<RoomGeometry> geometry;
};

/** How one view is drawn. */
struct RoomFrame {
    float view_projection[sys::kMatrixFloats] = {}; /**< As MeshDraw takes it. */
    std::optional<sys::TickView> tick_view;         /**< As MeshDraw takes it. */
    std::vector<RoomScale> rooms; /**< The animated color of each room. A room not named is full. */
};

/** Registers the surfaces, textures and lightmaps of a level as a lighting mode draws them.
 * Returns why it cannot, empty when done, and leaves out alone then. */
std::string build_room_world(const LightLevel &level, int mode, RoomWorld &out);

/** Submits one pass of one room as one native draw and returns its id. Zero for a room that has
 *  nothing in that pass, or whose geometry is no longer registered. */
uint64_t submit_room(const RoomWorld &world, const RoomFrame &frame, uint32_t room, uint32_t pass);

/** The rooms the host draws in place of the guest, over the ticks of a game. One thread uses it. */
class RoomPath {
  public:
    /** Starts a tick: frees the draws of three ticks ago and says whether the host draws the rooms
     *  of this level under this choice. With no level it takes none. The level is read when it or
     * the choice changes. Authentic takes the rooms of a level that has its light data. why is set
     * to the reason once, when a level cannot be drawn, and is empty otherwise. */
    bool take(const LightChoice &choice, std::optional<uint32_t> level, const LightFiles &files,
              std::string &why);
    /** Takes the camera, its tick and the room colors of the view that is drawn next. */
    void view(std::span<const float, sys::kMatrixFloats> view_projection,
              const std::optional<sys::TickView> &tick_view, std::vector<RoomScale> rooms);
    /** The name of the draw of one pass of one room, zero for none. It is worked out from the ticks
     *  since the level was read, the view of the tick, the room and the pass. */
    uint64_t draw(uint32_t room, uint32_t pass) const;
    /** Records a mark of this tick and returns its name, which is worked out from the ticks and the
     *  marks before it in the tick. */
    uint64_t mark(const std::optional<WorldMark> &world);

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
    uint64_t ticks_ = 0; /**< The ticks since the level was read. */
    uint64_t views_ = 0; /**< The views heard in this tick. */
    uint64_t named_ = 0; /**< The marks recorded in this tick. */
};
} // namespace dfs::renderer
