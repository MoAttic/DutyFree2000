// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_world.h"
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace dfs::renderer {
static bool same_pose(const sys::Pose &a, const sys::Pose &b) {
    return std::memcmp(&a, &b, sizeof a) == 0;
}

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

void WorldScene::bind(uint64_t id, MeshHandle mesh, MaterialHandle material, Cull cull) {
    std::lock_guard<std::mutex> lock(mutex_);
    Slot &slot = slots_[id];
    slot.mesh = mesh;
    slot.material = material;
    slot.cull = cull;
}

void WorldScene::set_active(uint64_t id, bool active) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = slots_.find(id); it != slots_.end())
        it->second.active = active;
}

bool WorldScene::remove(uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return slots_.erase(id) != 0;
}

void WorldScene::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    slots_.clear();
}

size_t WorldScene::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return slots_.size();
}

bool WorldScene::pose_at(uint64_t id, float alpha, sys::Pose &out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end())
        return false;
    out = sys::interpolate(it->second.previous, it->second.current, alpha, it->second.cut);
    return true;
}

bool WorldScene::moved(uint64_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = slots_.find(id);
    return it != slots_.end() && !same_pose(it->second.previous, it->second.current);
}

std::vector<WorldScene::Entity> WorldScene::blend(float alpha) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Entity> out;
    out.reserve(slots_.size());
    for (const auto &[id, slot] : slots_) {
        if (!slot.active)
            continue;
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

WorldScene &world_scene() {
    static WorldScene scene;
    return scene;
}

void model_from_pose(const sys::Pose &p, float out[16]) {
    const float x = p.rot[0], y = p.rot[1], z = p.rot[2], w = p.rot[3];
    const float r[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                           {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                           {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    // A row vector times the transpose of the rotation, then the position in row 3.
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col)
            out[row * 4 + col] = r[col][row];
        out[row * 4 + 3] = 0.0f;
    }
    for (int col = 0; col < 3; ++col)
        out[12 + col] = p.pos[col];
    out[15] = 1.0f;
}

void hor_plus_projection(float aspect_scale, float fov_degrees, float near_plane, float far_plane,
                         float out[16]) {
    constexpr float kPi = 3.14159265358979f;
    const float fov = fov_degrees > 0.0f && fov_degrees < 179.0f ? fov_degrees : 60.0f;
    const float scale = aspect_scale >= 1.0f ? aspect_scale : 1.0f;
    const float focal_y = 1.0f / std::tan(fov * kPi / 360.0f);
    const float range = far_plane - near_plane;
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = focal_y / (scale * 4.0f / 3.0f);
    out[5] = focal_y;
    out[10] = far_plane / range;
    out[11] = 1.0f;
    out[14] = -near_plane * far_plane / range;
}

static bool read_u32(std::span<const uint8_t> bytes, uint64_t at, uint32_t &out) {
    if (at > bytes.size() || bytes.size() - at < 4)
        return false;
    std::memcpy(&out, bytes.data() + at, 4);
    return true;
}

ObChunk lift_ob_chunk(std::span<const uint8_t> packets, std::span<const uint8_t> vertices,
                      uint32_t packet_index, uint32_t vertex_index) {
    ObChunk chunk;
    bool any = false;
    std::unordered_set<MeshHandle> seen;
    uint64_t packet = 16ull * packet_index, vertex = 12ull * vertex_index;
    for (;; packet += 16) {
        uint32_t flags;
        if (!read_u32(packets, packet, flags) || packets.size() - packet < 16)
            return chunk;
        ++chunk.packets;
        const uint32_t count = flags & 0x7fff;
        const uint64_t bytes = 12ull * count;
        if (vertex > vertices.size() || vertices.size() - vertex < bytes)
            return chunk;
        std::vector<Vertex> strip(count);
        bool finite = true;
        for (uint32_t i = 0; i < count; ++i) {
            float p[3];
            std::memcpy(p, vertices.data() + vertex + 12ull * i, sizeof p);
            for (float f : p)
                finite = finite && std::isfinite(f);
            strip[i].x = p[0], strip[i].y = p[1], strip[i].z = p[2];
        }
        vertex += bytes;
        if (count < 3 || !finite) {
            ++chunk.skipped;
        } else {
            std::vector<uint32_t> indices;
            indices.reserve(3ull * (count - 2));
            for (uint32_t i = 0; i + 2 < count; ++i) {
                if (i & 1)
                    indices.insert(indices.end(), {i + 1, i, i + 2});
                else
                    indices.insert(indices.end(), {i, i + 1, i + 2});
            }
            for (const Vertex &v : strip) {
                const float p[3] = {v.x, v.y, v.z};
                for (int k = 0; k < 3; ++k) {
                    chunk.bounds_min[k] = any ? std::fmin(chunk.bounds_min[k], p[k]) : p[k];
                    chunk.bounds_max[k] = any ? std::fmax(chunk.bounds_max[k], p[k]) : p[k];
                }
                any = true;
            }
            const MeshHandle handle = register_mesh(strip, indices);
            if (handle == kNoMesh)
                ++chunk.skipped;
            else if (seen.insert(handle).second)
                chunk.meshes.push_back(handle);
        }
        if (flags & 0x8000) {
            chunk.complete = true;
            return chunk;
        }
    }
}

WorldRender render_interpolated_world(float alpha, const float proj[16], WorldScene &scene) {
    WorldRender result;
    auto &camera = sys::live_camera();
    sys::Pose start, end;
    if (!camera.pose_at(0.0f, start) || !camera.pose_at(1.0f, end))
        return result;
    const std::vector<WorldScene::Entity> entities = scene.blend(alpha);
    bool changed = !same_pose(start, end);
    for (const auto &e : entities)
        changed = changed || e.moved;
    if (!changed)
        return result;
    float view[16];
    if (!camera.view_at(alpha, view))
        return result;
    float view_projection[16];
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float s = 0;
            for (int k = 0; k < 4; ++k)
                s += view[row * 4 + k] * proj[k * 4 + col];
            view_projection[row * 4 + col] = s;
        }
    MaterialDef fallback;
    fallback.depth_test = fallback.depth_write = true;
    const MaterialHandle default_material = register_material(fallback);
    for (const auto &e : entities) {
        if (e.mesh == kNoMesh)
            continue;
        MeshDraw d;
        d.mesh = e.mesh;
        d.material = e.material != kNoMaterial ? e.material : default_material;
        d.cull = e.cull;
        model_from_pose(e.pose, d.model);
        std::memcpy(d.view_projection, view_projection, sizeof view_projection);
        const uint64_t id = submit_mesh(d);
        if (!id)
            continue;
        if (!result.first_id)
            result.first_id = id;
        ++result.draws;
    }
    return result;
}

static std::mutex g_callback_mutex;
static WorldCallback g_callback;

void set_world_callback(WorldCallback callback) {
    std::lock_guard<std::mutex> lock(g_callback_mutex);
    g_callback = std::move(callback);
}

bool world_callback_active() {
    std::lock_guard<std::mutex> lock(g_callback_mutex);
    return static_cast<bool>(g_callback);
}

void run_world_callback(double alpha) {
    WorldCallback callback;
    {
        std::lock_guard<std::mutex> lock(g_callback_mutex);
        callback = g_callback;
    }
    if (callback)
        callback(alpha);
}
} // namespace dfs::renderer
