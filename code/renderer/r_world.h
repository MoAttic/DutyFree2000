// SPDX-License-Identifier: GPL-3.0-or-later
/** The native world seam. A pose table keeps the previous and current tick transform of every
 *  entity by id, ob chunks lift into registered meshes, and an interpolated draw blends the camera
 *  and the entities at the sub tick alpha for presents between ticks. Nothing here has a fixed
 *  count. The pose table and the callback are thread safe. */
#pragma once
#include "r_native.h"
#include "sys/sys_interp.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace dfs::renderer {
/** Previous and current tick pose of each entity by id. A first commit, a cut flag or a step past
 *  the teleport distance snaps: the blend draws the current pose. */
class WorldScene {
  public:
    /** Makes the entity active with this pose as the current tick and its old current as
     *  previous. */
    void commit(uint64_t id, const sys::Pose &pose, bool cut = false);
    /** Sets what the entity draws: kNoMesh draws nothing. */
    void bind(uint64_t id, MeshHandle mesh, MaterialHandle material, Cull cull = Cull::None);
    /** Shows or hides an entity, ignoring an unknown id. */
    void set_active(uint64_t id, bool active);
    /** Forgets an entity and says whether it existed. */
    bool remove(uint64_t id);
    /** Forgets every entity. */
    void clear();
    /** Counts the entities, active or not. */
    size_t size() const;
    /** Blends one entity's pose at alpha, and false for an unknown id. */
    bool pose_at(uint64_t id, float alpha, sys::Pose &out) const;
    /** Says whether the entity changed pose between the last two ticks, including a snap. */
    bool moved(uint64_t id) const;

    /** One active entity blended at the asked alpha. */
    struct Entity {
        uint64_t id = 0;
        sys::Pose pose; // blended at the asked alpha
        MeshHandle mesh = kNoMesh;
        MaterialHandle material = kNoMaterial;
        Cull cull = Cull::None;
        bool moved = false;
    };
    /** Blends the active entities at alpha, in no particular order. */
    std::vector<Entity> blend(float alpha) const;

  private:
    /** What the scene keeps for one entity. */
    struct Slot {
        sys::Pose previous, current;
        bool cut = true, active = true;
        MeshHandle mesh = kNoMesh;
        MaterialHandle material = kNoMaterial;
        Cull cull = Cull::None;
    };
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, Slot> slots_;
};
/** Returns the scene of the process. */
WorldScene &world_scene();

/** Writes a model matrix for row vectors from a pose: rotation then translation, local to world. */
void model_from_pose(const sys::Pose &pose, float out[sys::kMatrixFloats]);
/** Writes a hor plus projection for row vectors, depth 0 at near to w at far. The vertical field
 *  of view in degrees stays put (zero or less is 60) and the horizontal one grows with
 *  aspect_scale, the widening over 4 by 3 that `sys::view_aspect_scale` gives: 1 for 4 by 3, 4/3
 *  for 16 by 9, 7/4 for 21 by 9. */
void hor_plus_projection(float aspect_scale, float fov_degrees, float near_plane, float far_plane,
                         float out[sys::kMatrixFloats]);

/** The ob chunk layout of the native scene code: packets are 16 byte records starting at
 *  16 * packet_index, each led by a word whose low 15 bits count vertices and whose bit 15 ends the
 *  chunk. Vertices follow in 12 byte x, y, z floats from 12 * vertex_index, packet after packet.
 *  Each packet is a triangle strip and registers as one mesh. Equal packets share one handle. */
struct ObChunk {
    std::vector<MeshHandle> meshes; // unique handles in first seen order
    float bounds_min[sys::kPositionComponents]{}, bounds_max[sys::kPositionComponents]{};
    uint32_t packets = 0;  // packets read, lifted or not
    uint32_t skipped = 0;  // under 3 vertices, non finite, or outside the buffers
    bool complete = false; // the end flag was reached inside both buffers
};
/** Lifts an ob chunk reading only inside the two spans. A short buffer, an index past the end or a
 *  packet whose vertices run out stops the lift with complete false and keeps what was lifted
 *  before. */
ObChunk lift_ob_chunk(std::span<const uint8_t> packets, std::span<const uint8_t> vertices,
                      uint32_t packet_index, uint32_t vertex_index);

/** What an interpolated world draw submitted. */
struct WorldRender {
    size_t draws = 0;
    uint64_t first_id = 0; // the id of the first draw, 0 when none
};
/** Draws the scene at alpha: the live camera and the active entities blended, times proj (16
 *  floats from hor_plus_projection). Submits nothing when there is no live camera or when nothing
 *  in the scene changed between the last two ticks, since the guest frame is already right. Draws
 *  are white, depth tested and written. */
WorldRender render_interpolated_world(float alpha, const float proj[sys::kMatrixFloats],
                                      WorldScene &scene = world_scene());

/** The callback a native world registers to refresh its draws at each extra present. */
using WorldCallback = std::function<void(double alpha)>;
/** Installs the world callback, or clears it with an empty one. */
void set_world_callback(WorldCallback callback);
/** Says whether a world callback is installed. */
bool world_callback_active();
/** Calls the callback with alpha when one is set. The present loop calls this for each extra
 *  present. */
void run_world_callback(double alpha);
} // namespace dfs::renderer
