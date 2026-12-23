// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_world.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <unordered_set>

namespace dfs::renderer {
namespace {
/** The bytes of one packet record and of one x, y, z vertex in an ob chunk. */
constexpr uint64_t kPacketBytes = 16;
constexpr uint64_t kVertexBytes = 12;
/** The low 15 bits of a packet's first word count its vertices and bit 15 ends the chunk. */
constexpr uint32_t kCountMask = 0x7fff;
constexpr uint32_t kEndFlag = 0x8000;
/** A strip needs this many vertices to make a triangle. */
constexpr uint32_t kMinStripVertices = 3;
/** The widest vertical field of view accepted, in degrees. */
constexpr float kMaxFovDegrees = 179.0f;
constexpr float kPi = 3.14159265358979f;
/** The 4 by 3 aspect that an aspect scale of one stands for. */
constexpr float kBaseAspect = sys::kBaseAspectWidth / sys::kBaseAspectHeight;
/** The indices a triangle takes in a list. */
constexpr size_t kIndicesPerTriangle = 3;
/** The degrees of a full turn, which turns a full field of view into a half angle in radians. */
constexpr float kFullTurnDegrees = 360.0f;

/** The float offset of a row and column in a row major 4 by 4 matrix. */
constexpr int at(int row, int col) {
    return row * sys::kMatrixSide + col;
}

/** Says whether two poses hold the same position and rotation. */
bool same_pose(const sys::Pose &a, const sys::Pose &b) {
    return std::equal(std::begin(a.pos), std::end(a.pos), std::begin(b.pos)) &&
           std::equal(std::begin(a.rot), std::end(a.rot), std::begin(b.rot));
}

/** Reads a 32 bit word at a byte offset, and false when it does not fit inside the span. */
bool read_u32(std::span<const uint8_t> bytes, uint64_t offset, uint32_t &out) {
    if (offset > bytes.size() || bytes.size() - offset < sizeof out) {
        return false;
    }
    std::memcpy(&out, bytes.data() + offset, sizeof out);
    return true;
}

/** The state of one ob chunk lift: the chunk so far, whether bounds have a first point and which
 *  meshes were already listed. */
struct LiftState {
    ObChunk chunk;
    bool any = false;
    std::unordered_set<MeshHandle> seen;
};

/** Reads count vertices of a strip, and false when any coordinate is not finite. */
bool read_strip(std::span<const uint8_t> vertices, uint64_t vertex, uint32_t count,
                std::vector<Vertex> &strip) {
    bool finite = true;
    for (uint32_t i = 0; i < count; ++i) {
        float p[sys::kPositionComponents];
        std::memcpy(p, vertices.data() + vertex + kVertexBytes * i, sizeof p);
        for (float f : p) {
            finite = finite && std::isfinite(f);
        }
        strip[i].x = p[0], strip[i].y = p[1], strip[i].z = p[2];
    }
    return finite;
}

/** Turns a strip of count vertices into a triangle list with alternating winding. */
std::vector<uint32_t> strip_indices(uint32_t count) {
    std::vector<uint32_t> indices;
    indices.reserve(kIndicesPerTriangle * (count - 2));
    for (uint32_t i = 0; i + 2 < count; ++i) {
        if (i & 1u) {
            indices.insert(indices.end(), {i + 1, i, i + 2});
        } else {
            indices.insert(indices.end(), {i, i + 1, i + 2});
        }
    }
    return indices;
}

/** Grows the chunk bounds to hold every vertex of a strip. */
void grow_bounds(LiftState &lift, const std::vector<Vertex> &strip) {
    for (const Vertex &v : strip) {
        const float p[sys::kPositionComponents] = {v.x, v.y, v.z};
        for (int k = 0; k < sys::kPositionComponents; ++k) {
            lift.chunk.bounds_min[k] = lift.any ? std::fmin(lift.chunk.bounds_min[k], p[k]) : p[k];
            lift.chunk.bounds_max[k] = lift.any ? std::fmax(lift.chunk.bounds_max[k], p[k]) : p[k];
        }
        lift.any = true;
    }
}

/** Registers one good strip as a mesh and counts it as lifted, skipped or already seen. */
void register_strip(LiftState &lift, const std::vector<Vertex> &strip, uint32_t count) {
    grow_bounds(lift, strip);
    const MeshHandle handle = register_mesh(strip, strip_indices(count));
    if (handle == kNoMesh) {
        ++lift.chunk.skipped;
    } else if (lift.seen.insert(handle).second) {
        lift.chunk.meshes.push_back(handle);
    }
}

/** Lifts the strip of one packet, skipping it when it is too short or has a bad coordinate. */
void lift_strip(LiftState &lift, std::span<const uint8_t> vertices, uint64_t vertex,
                uint32_t count) {
    std::vector<Vertex> strip(count);
    const bool finite = read_strip(vertices, vertex, count, strip);
    if (count < kMinStripVertices || !finite) {
        ++lift.chunk.skipped;
        return;
    }
    register_strip(lift, strip, count);
}

/** Tells whether a view or any entity moved between the last two ticks. */
bool scene_changed(const sys::Pose &start, const sys::Pose &end,
                   const std::vector<WorldScene::Entity> &entities) {
    bool changed = !same_pose(start, end);
    for (const auto &e : entities) {
        changed = changed || e.moved;
    }
    return changed;
}

/** Multiplies a view by a projection, both 4 by 4 row major. */
void multiply_matrices(const float view[sys::kMatrixFloats], const float proj[sys::kMatrixFloats],
                       float out[sys::kMatrixFloats]) {
    for (int row = 0; row < sys::kMatrixSide; ++row) {
        for (int col = 0; col < sys::kMatrixSide; ++col) {
            float s = 0;
            for (int k = 0; k < sys::kMatrixSide; ++k) {
                s += view[at(row, k)] * proj[at(k, col)];
            }
            out[at(row, col)] = s;
        }
    }
}

/** Submits one mesh draw per bound entity and records how many were taken. */
void submit_entities(const std::vector<WorldScene::Entity> &entities,
                     const float view_projection[sys::kMatrixFloats], WorldRender &result) {
    MaterialDef fallback;
    fallback.depth_test = fallback.depth_write = true;
    const MaterialHandle default_material = register_material(fallback);
    for (const auto &e : entities) {
        if (e.mesh == kNoMesh) {
            continue;
        }
        MeshDraw d;
        d.mesh = e.mesh;
        d.material = e.material != kNoMaterial ? e.material : default_material;
        d.cull = e.cull;
        model_from_pose(e.pose, d.model);
        std::memcpy(d.view_projection, view_projection, sizeof d.view_projection);
        const uint64_t id = submit_mesh(d);
        if (!id) {
            continue;
        }
        if (!result.first_id) {
            result.first_id = id;
        }
        ++result.draws;
    }
}

std::mutex g_callback_mutex;
WorldCallback g_callback;
} // namespace

/** Records a new tick pose for an entity, snapping a first commit or a cut. */
void WorldScene::commit(uint64_t id, const sys::Pose &pose, bool cut) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto [it, fresh] = slots_.try_emplace(id);
    Slot &slot = it->second;
    if (fresh) {
        slot.previous = slot.current = pose;
        slot.cut = true;
    } else {
        slot.previous = slot.current;
        slot.current = pose;
        slot.cut = sys::teleported(slot.previous, slot.current, cut);
    }
    slot.active = true;
}

/** Sets what an entity draws. */
void WorldScene::bind(uint64_t id, MeshHandle mesh, MaterialHandle material, Cull cull) {
    std::lock_guard<std::mutex> lock(mutex_);
    Slot &slot = slots_[id];
    slot.mesh = mesh;
    slot.material = material;
    slot.cull = cull;
}

/** Shows or hides an entity that exists. */
void WorldScene::set_active(uint64_t id, bool active) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = slots_.find(id); it != slots_.end()) {
        it->second.active = active;
    }
}

/** Forgets an entity and says whether it existed. */
bool WorldScene::remove(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return slots_.erase(id) != 0;
}

/** Forgets every entity. */
void WorldScene::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    slots_.clear();
}

/** Counts the entities. */
size_t WorldScene::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return slots_.size();
}

/** Blends one entity's pose, and false when it is unknown. */
bool WorldScene::pose_at(uint64_t id, float alpha, sys::Pose &out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        return false;
    }
    out = sys::interpolate(it->second.previous, it->second.current, alpha, it->second.cut);
    return true;
}

/** Says whether an entity changed pose between the last two ticks. */
bool WorldScene::moved(uint64_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = slots_.find(id);
    return it != slots_.end() && !same_pose(it->second.previous, it->second.current);
}

/** Blends every active entity at alpha. */
std::vector<WorldScene::Entity> WorldScene::blend(float alpha) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Entity> out;
    out.reserve(slots_.size());
    for (const auto &[id, slot] : slots_) {
        if (!slot.active) {
            continue;
        }
        Entity e;
        e.id = id;
        e.pose = sys::interpolate(slot.previous, slot.current, alpha, slot.cut);
        e.mesh = slot.mesh;
        e.material = slot.material;
        e.cull = slot.cull;
        e.moved = !same_pose(slot.previous, slot.current);
        out.push_back(e);
    }
    return out;
}

/** Returns the scene of the process. */
WorldScene &world_scene() {
    static WorldScene scene;
    return scene;
}

/** Writes the model matrix of a pose: the transposed rotation, then the position in row 3. */
void model_from_pose(const sys::Pose &p, float out[sys::kMatrixFloats]) {
    const float x = p.rot[0], y = p.rot[1], z = p.rot[2], w = p.rot[sys::kQuaternionW];
    const float r[sys::kPositionComponents][sys::kPositionComponents] = {
        {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
        {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
        {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    // A row vector times the transpose of the rotation, then the position in row 3.
    for (int row = 0; row < sys::kPositionComponents; ++row) {
        for (int col = 0; col < sys::kPositionComponents; ++col) {
            out[at(row, col)] = r[col][row];
        }
        out[at(row, sys::kPositionComponents)] = 0.0f;
    }
    for (int col = 0; col < sys::kPositionComponents; ++col) {
        out[sys::kTranslationOffset + col] = p.pos[col];
    }
    out[sys::kMatrixFloats - 1] = 1.0f;
}

/** Writes a hor plus projection for row vectors, with the vertical field of view fixed. */
void hor_plus_projection(float aspect_scale, float fov_degrees, float near_plane, float far_plane,
                         float out[sys::kMatrixFloats]) {
    const float fov =
        fov_degrees > 0.0f && fov_degrees < kMaxFovDegrees ? fov_degrees : sys::kDefaultFovDegrees;
    const float scale = aspect_scale >= 1.0f ? aspect_scale : 1.0f;
    const float focal_y = 1.0f / std::tan(fov * kPi / kFullTurnDegrees);
    const float range = far_plane - near_plane;
    std::memset(out, 0, sys::kMatrixFloats * sizeof(float));
    out[at(0, 0)] = focal_y / (scale * kBaseAspect);
    out[at(1, 1)] = focal_y;
    out[at(2, 2)] = far_plane / range;
    out[at(2, sys::kPositionComponents)] = 1.0f;
    out[at(sys::kPositionComponents, 2)] = -near_plane * far_plane / range;
}

/** Lifts the strip packets of an ob chunk into registered meshes, stopping at the first packet
 *  that does not fit the buffers. */
ObChunk lift_ob_chunk(std::span<const uint8_t> packets, std::span<const uint8_t> vertices,
                      uint32_t packet_index, uint32_t vertex_index) {
    LiftState lift;
    uint64_t packet = kPacketBytes * packet_index, vertex = kVertexBytes * vertex_index;
    for (;; packet += kPacketBytes) {
        uint32_t flags;
        if (!read_u32(packets, packet, flags) || packets.size() - packet < kPacketBytes) {
            return lift.chunk;
        }
        ++lift.chunk.packets;
        const uint32_t count = flags & kCountMask;
        const uint64_t bytes = kVertexBytes * count;
        if (vertex > vertices.size() || vertices.size() - vertex < bytes) {
            return lift.chunk;
        }
        lift_strip(lift, vertices, vertex, count);
        vertex += bytes;
        if (flags & kEndFlag) {
            lift.chunk.complete = true;
            return lift.chunk;
        }
    }
}

/** Submits the camera and entities blended at alpha, when anything moved between the ticks. */
WorldRender render_interpolated_world(float alpha, const float proj[sys::kMatrixFloats],
                                      WorldScene &scene) {
    WorldRender result;
    auto &camera = sys::live_camera();
    sys::Pose start, end;
    if (!camera.pose_at(0.0f, start) || !camera.pose_at(1.0f, end)) {
        return result;
    }
    const std::vector<WorldScene::Entity> entities = scene.blend(alpha);
    if (!scene_changed(start, end, entities)) {
        return result;
    }
    float view[sys::kMatrixFloats];
    if (!camera.view_at(alpha, view)) {
        return result;
    }
    float view_projection[sys::kMatrixFloats];
    multiply_matrices(view, proj, view_projection);
    submit_entities(entities, view_projection, result);
    return result;
}

/** Installs the callback the present loop runs for each extra present, or clears it. */
void set_world_callback(WorldCallback callback) {
    std::lock_guard<std::mutex> lock(g_callback_mutex);
    g_callback = std::move(callback);
}

/** Says whether a callback is installed. */
bool world_callback_active() {
    std::lock_guard<std::mutex> lock(g_callback_mutex);
    return static_cast<bool>(g_callback);
}

/** Runs the installed callback outside the lock, doing nothing when there is none. */
void run_world_callback(double alpha) {
    WorldCallback callback;
    {
        std::lock_guard<std::mutex> lock(g_callback_mutex);
        callback = g_callback;
    }
    if (callback) {
        callback(alpha);
    }
}
} // namespace dfs::renderer
