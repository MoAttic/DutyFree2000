// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_native.h"
#include <algorithm>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace dfs::renderer {
namespace {
struct Registry {
    std::mutex lock;
    // Deques keep element addresses stable as they grow, so returned pointers stay valid until a
    // clear.
    std::deque<Texture> textures;
    std::unordered_multimap<uint64_t, TextureHandle> by_content;
    std::deque<MaterialDef> materials;
    std::deque<Mesh> meshes;
    std::unordered_multimap<uint64_t, MeshHandle> mesh_by_content;
    std::deque<std::unique_ptr<NativeDraw>> draws; // ordered by id, front is the oldest kept
    uint64_t first_id = 1, next_id = 1;
    uint64_t epoch = 1;
};

Registry &registry() {
    static Registry r;
    return r;
}

uint64_t content_hash(uint32_t width, uint32_t height, std::span<const uint32_t> texels) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            h ^= (v >> (8 * i)) & 255u;
            h *= 1099511628211ull;
        }
    };
    mix(width);
    mix(height);
    for (uint32_t t : texels)
        mix(t);
    return h;
}

uint64_t mesh_hash(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void *data, size_t size) {
        const auto *p = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < size; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    const uint64_t counts[2] = {vertices.size(), indices.size()};
    mix(counts, sizeof counts);
    mix(vertices.data(), vertices.size_bytes());
    mix(indices.data(), indices.size_bytes());
    return h;
}

// Appends under the lock and returns the new id.
uint64_t push_draw(Registry &r, std::unique_ptr<NativeDraw> d) {
    d->id = r.next_id++;
    if (r.draws.empty())
        r.first_id = d->id;
    const uint64_t id = d->id;
    r.draws.push_back(std::move(d));
    return id;
}
} // namespace

MeshHandle register_mesh(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    if (vertices.empty())
        return kNoMesh;
    const size_t count = indices.empty() ? vertices.size() : indices.size();
    if (count % 3)
        return kNoMesh;
    for (uint32_t i : indices)
        if (i >= vertices.size())
            return kNoMesh;
    auto &r = registry();
    const uint64_t hash = mesh_hash(vertices, indices);
    std::lock_guard guard(r.lock);
    auto [first, last] = r.mesh_by_content.equal_range(hash);
    for (auto it = first; it != last; ++it) {
        const Mesh &m = r.meshes[it->second];
        if (m.vertices.size() == vertices.size() && m.indices.size() == indices.size() &&
            !std::memcmp(m.vertices.data(), vertices.data(), vertices.size_bytes()) &&
            (indices.empty() ||
             !std::memcmp(m.indices.data(), indices.data(), indices.size_bytes())))
            return it->second;
    }
    if (r.meshes.size() >= kNoMesh)
        return kNoMesh;
    const auto handle = MeshHandle(r.meshes.size());
    r.meshes.push_back({{vertices.begin(), vertices.end()}, {indices.begin(), indices.end()}});
    r.mesh_by_content.emplace(hash, handle);
    return handle;
}

const Mesh *mesh(MeshHandle handle) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return handle < r.meshes.size() ? &r.meshes[handle] : nullptr;
}

size_t mesh_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.meshes.size();
}

uint64_t submit_mesh(const MeshDraw &draw) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (draw.mesh >= r.meshes.size() || draw.material >= r.materials.size())
        return 0;
    auto d = std::make_unique<NativeDraw>();
    d->kind = DrawKind::Mesh;
    d->material = draw.material;
    d->mesh = draw;
    return push_draw(r, std::move(d));
}

TextureHandle register_texture(uint32_t width, uint32_t height, std::span<const uint32_t> texels) {
    if (!width || !height || uint64_t(width) * height != texels.size())
        return kNoTexture;
    auto &r = registry();
    const uint64_t hash = content_hash(width, height, texels);
    std::lock_guard guard(r.lock);
    auto [first, last] = r.by_content.equal_range(hash);
    for (auto it = first; it != last; ++it) {
        const Texture &t = r.textures[it->second];
        if (t.width == width && t.height == height &&
            std::equal(t.texels.begin(), t.texels.end(), texels.begin(), texels.end()))
            return it->second;
    }
    if (r.textures.size() >= kNoTexture)
        return kNoTexture;
    const auto handle = TextureHandle(r.textures.size());
    r.textures.push_back({width, height, {texels.begin(), texels.end()}});
    r.by_content.emplace(hash, handle);
    return handle;
}

const Texture *texture(TextureHandle handle) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return handle < r.textures.size() ? &r.textures[handle] : nullptr;
}

MaterialHandle register_material(const MaterialDef &def) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (def.texture != kNoTexture && def.texture >= r.textures.size())
        return kNoMaterial;
    for (size_t i = 0; i < r.materials.size(); ++i)
        if (r.materials[i] == def)
            return MaterialHandle(i);
    if (r.materials.size() >= kNoMaterial)
        return kNoMaterial;
    r.materials.push_back(def);
    return MaterialHandle(r.materials.size() - 1);
}

const MaterialDef *material(MaterialHandle handle) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return handle < r.materials.size() ? &r.materials[handle] : nullptr;
}

size_t texture_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.textures.size();
}

size_t material_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.materials.size();
}

void registry_clear() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    r.textures.clear();
    r.by_content.clear();
    r.materials.clear();
    r.meshes.clear();
    r.mesh_by_content.clear();
    r.draws.clear();
    r.first_id = r.next_id;
    ++r.epoch;
}

uint64_t registry_epoch() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.epoch;
}

uint64_t submit_quads(std::span<const Quad> quads, MaterialHandle material, float ref_width,
                      float ref_height) {
    if (quads.empty() || !(ref_width > 0) || !(ref_height > 0))
        return 0;
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (material >= r.materials.size())
        return 0;
    auto d = std::make_unique<NativeDraw>();
    d->material = material;
    d->ref_width = ref_width;
    d->ref_height = ref_height;
    d->quads.assign(quads.begin(), quads.end());
    return push_draw(r, std::move(d));
}

const NativeDraw *draw(uint64_t id) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (r.draws.empty() || id < r.first_id || id - r.first_id >= r.draws.size())
        return nullptr;
    return r.draws[id - r.first_id].get();
}

uint64_t next_draw_id() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.next_id;
}

void release_draws_before(uint64_t mark) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    while (!r.draws.empty() && r.first_id < mark) {
        r.draws.pop_front();
        ++r.first_id;
    }
    if (r.draws.empty())
        r.first_id = std::max(r.first_id, std::min(mark, r.next_id));
}

size_t draw_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.draws.size();
}
} // namespace dfs::renderer
