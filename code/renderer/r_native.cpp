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
/** The 64 bit FNV offset basis and prime that hash content. */
constexpr uint64_t kFnvOffset = 1469598103934665603ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;
/** Bytes in a word, and the bits in a byte. */
constexpr unsigned kWordBytes = 4;
constexpr unsigned kByteBits = 8;
constexpr uint32_t kByteMask = 255u;
/** Vertices per triangle. */
constexpr size_t kTriangleVertices = 3;

/** Everything the registry owns, behind one lock. */
struct Registry {
    std::mutex lock;
    // Deques keep element addresses stable as they grow, so returned pointers stay valid until a
    // clear.
    std::deque<Texture> textures;
    std::unordered_multimap<uint64_t, TextureHandle> by_content;
    std::deque<MaterialDef> materials;
    std::deque<Mesh> meshes;
    std::unordered_multimap<uint64_t, MeshHandle> mesh_by_content;
    std::deque<std::shared_ptr<const NativeDraw>> draws; // the kept ones only, ordered by id
    std::unordered_map<uint64_t, uint64_t> named;        // the id of each named draw
    uint64_t next_id = 1;
    uint64_t epoch = 1;
};

/** The one registry of the process. */
Registry &registry() {
    static Registry r;
    return r;
}

/** Hashes a texture's size and texels so equal textures find each other. */
uint64_t content_hash(uint32_t width, uint32_t height, std::span<const uint32_t> texels) {
    uint64_t h = kFnvOffset;
    auto mix = [&h](uint32_t v) {
        for (unsigned i = 0; i < kWordBytes; ++i) {
            h ^= (v >> (kByteBits * i)) & kByteMask;
            h *= kFnvPrime;
        }
    };
    mix(width);
    mix(height);
    for (uint32_t t : texels) {
        mix(t);
    }
    return h;
}

/** Hashes a mesh's counts, vertices and indices so equal meshes find each other. */
uint64_t mesh_hash(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    uint64_t h = kFnvOffset;
    auto mix = [&h](const void *data, size_t size) {
        const auto *p = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < size; ++i) {
            h ^= p[i];
            h *= kFnvPrime;
        }
    };
    const uint64_t counts[2] = {vertices.size(), indices.size()};
    mix(counts, sizeof counts);
    mix(vertices.data(), vertices.size_bytes());
    mix(indices.data(), indices.size_bytes());
    return h;
}

/** Appends a draw under the lock and returns its new id. */
uint64_t push_draw(Registry &r, std::unique_ptr<NativeDraw> d) {
    d->id = r.next_id++;
    const uint64_t id = d->id;
    r.draws.push_back(std::move(d));
    return id;
}

/** Finds where the kept draws with an id of at least this one start. The caller holds the lock. */
auto draws_from(Registry &r, uint64_t id) {
    return std::ranges::lower_bound(r.draws, id, {}, [](const auto &d) { return d->id; });
}

/** Checks a vertex list and index list: whole triangles and every index inside the vertices. */
bool mesh_is_valid(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    if (vertices.empty()) {
        return false;
    }
    const size_t count = indices.empty() ? vertices.size() : indices.size();
    if (count % kTriangleVertices) {
        return false;
    }
    return std::all_of(indices.begin(), indices.end(),
                       [&](uint32_t i) { return i < vertices.size(); });
}

/** Tells whether a stored mesh holds exactly these vertices and indices. */
bool mesh_equals(const Mesh &m, std::span<const Vertex> vertices,
                 std::span<const uint32_t> indices) {
    const bool sized = m.vertices.size() == vertices.size() && m.indices.size() == indices.size();
    const bool same_vertices =
        sized && !std::memcmp(m.vertices.data(), vertices.data(), vertices.size_bytes());
    if (!same_vertices) {
        return false;
    }
    return indices.empty() || !std::memcmp(m.indices.data(), indices.data(), indices.size_bytes());
}

/** Finds the handle of an equal mesh under the hash, or kNoMesh. The caller holds the lock. */
MeshHandle find_mesh(const Registry &r, uint64_t hash, std::span<const Vertex> vertices,
                     std::span<const uint32_t> indices) {
    auto [first, last] = r.mesh_by_content.equal_range(hash);
    for (auto it = first; it != last; ++it) {
        if (mesh_equals(r.meshes[it->second], vertices, indices)) {
            return it->second;
        }
    }
    return kNoMesh;
}

/** Finds the handle of an equal texture under the hash, or kNoTexture. The caller holds the
 *  lock. */
TextureHandle find_texture(const Registry &r, uint64_t hash, uint32_t width, uint32_t height,
                           std::span<const uint32_t> texels) {
    auto [first, last] = r.by_content.equal_range(hash);
    for (auto it = first; it != last; ++it) {
        const Texture &t = r.textures[it->second];
        if (t.width == width && t.height == height &&
            std::equal(t.texels.begin(), t.texels.end(), texels.begin(), texels.end())) {
            return it->second;
        }
    }
    return kNoTexture;
}
/** Says whether a mesh draw names what the registry holds. The caller holds the lock. */
bool draw_is_valid(const Registry &r, const MeshDraw &draw) {
    if (draw.mesh >= r.meshes.size() || draw.material >= r.materials.size()) {
        return false;
    }
    if (draw.resident && draw.cull != Cull::None) {
        return false;
    }
    if (draw.index_count == 0) {
        return draw.first_index == 0;
    }
    const uint64_t end = uint64_t{draw.first_index} + draw.index_count;
    const bool whole =
        draw.first_index % kTriangleVertices == 0 && draw.index_count % kTriangleVertices == 0;
    return whole && end <= r.meshes[draw.mesh].indices.size();
}
} // namespace

/** Stores a mesh once however often it is registered. */
MeshHandle register_mesh(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    if (!mesh_is_valid(vertices, indices)) {
        return kNoMesh;
    }
    auto &r = registry();
    const uint64_t hash = mesh_hash(vertices, indices);
    std::lock_guard guard(r.lock);
    if (const MeshHandle found = find_mesh(r, hash, vertices, indices); found != kNoMesh) {
        return found;
    }
    if (r.meshes.size() >= kNoMesh) {
        return kNoMesh;
    }
    const auto handle = MeshHandle(r.meshes.size());
    r.meshes.push_back({{vertices.begin(), vertices.end()}, {indices.begin(), indices.end()}});
    r.mesh_by_content.emplace(hash, handle);
    return handle;
}

/** Looks up a mesh by handle. */
const Mesh *mesh(MeshHandle handle) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return handle < r.meshes.size() ? &r.meshes[handle] : nullptr;
}

/** Counts the registered meshes. */
size_t mesh_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.meshes.size();
}

/** Records one mesh draw and returns its id, zero for an unknown mesh or material. */
uint64_t submit_mesh(const MeshDraw &draw) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (!draw_is_valid(r, draw)) {
        return 0;
    }
    auto d = std::make_unique<NativeDraw>();
    d->kind = DrawKind::Mesh;
    d->meshes.push_back(draw);
    return push_draw(r, std::move(d));
}

/** Records several mesh draws under one id. */
uint64_t submit_meshes(std::vector<MeshDraw> draws) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    const bool valid = std::all_of(draws.begin(), draws.end(),
                                   [&r](const MeshDraw &draw) { return draw_is_valid(r, draw); });
    if (draws.empty() || !valid) {
        return 0;
    }
    auto d = std::make_unique<NativeDraw>();
    d->kind = DrawKind::Mesh;
    d->meshes = std::move(draws);
    return push_draw(r, std::move(d));
}

/** Stores a texture once however often it is registered. */
TextureHandle register_texture(uint32_t width, uint32_t height, std::span<const uint32_t> texels) {
    if (!width || !height || uint64_t(width) * height != texels.size()) {
        return kNoTexture;
    }
    auto &r = registry();
    const uint64_t hash = content_hash(width, height, texels);
    std::lock_guard guard(r.lock);
    if (const TextureHandle found = find_texture(r, hash, width, height, texels);
        found != kNoTexture) {
        return found;
    }
    if (r.textures.size() >= kNoTexture) {
        return kNoTexture;
    }
    const auto handle = TextureHandle(r.textures.size());
    r.textures.push_back({width, height, {texels.begin(), texels.end()}});
    r.by_content.emplace(hash, handle);
    return handle;
}

/** Looks up a texture by handle. */
const Texture *texture(TextureHandle handle) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return handle < r.textures.size() ? &r.textures[handle] : nullptr;
}

/** Stores a material once however often it is registered. */
MaterialHandle register_material(const MaterialDef &def) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    const auto held = [&r](TextureHandle handle) {
        return handle == kNoTexture || handle < r.textures.size();
    };
    if (!held(def.texture) || !held(def.lightmap)) {
        return kNoMaterial;
    }
    for (size_t i = 0; i < r.materials.size(); ++i) {
        if (r.materials[i] == def) {
            return MaterialHandle(i);
        }
    }
    if (r.materials.size() >= kNoMaterial) {
        return kNoMaterial;
    }
    r.materials.push_back(def);
    return MaterialHandle(r.materials.size() - 1);
}

/** Looks up a material by handle. */
const MaterialDef *material(MaterialHandle handle) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return handle < r.materials.size() ? &r.materials[handle] : nullptr;
}

/** Counts the registered textures. */
size_t texture_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.textures.size();
}

/** Counts the registered materials. */
size_t material_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.materials.size();
}

/** Drops everything and starts a new epoch so old handles cannot match new content. */
void registry_clear() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    r.textures.clear();
    r.by_content.clear();
    r.materials.clear();
    r.meshes.clear();
    r.mesh_by_content.clear();
    r.draws.clear();
    r.named.clear();
    ++r.epoch;
}

/** Reads the registry epoch. */
uint64_t registry_epoch() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.epoch;
}

/** Records one quad draw and returns its id, zero for no quads or a bad material or space. */
uint64_t submit_quads(std::span<const Quad> quads, MaterialHandle material, float ref_width,
                      float ref_height) {
    if (quads.empty() || !(ref_width > 0) || !(ref_height > 0)) {
        return 0;
    }
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (material >= r.materials.size()) {
        return 0;
    }
    auto d = std::make_unique<NativeDraw>();
    d->material = material;
    d->ref_width = ref_width;
    d->ref_height = ref_height;
    d->quads.assign(quads.begin(), quads.end());
    return push_draw(r, std::move(d));
}

/** Records a mark. */
uint64_t submit_mark(const std::optional<WorldMark> &world) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    auto d = std::make_unique<NativeDraw>();
    d->kind = DrawKind::Mark;
    d->world = world;
    return push_draw(r, std::move(d));
}

/** Looks up a kept draw by id, null once it was released. */
const NativeDraw *draw(uint64_t id) {
    return share_draw(id).get();
}

/** Shares a kept draw by id, null once it was released. */
std::shared_ptr<const NativeDraw> share_draw(uint64_t id) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    if (id & kDrawNameBit) {
        const auto found = r.named.find(id);
        if (found == r.named.end()) {
            return nullptr;
        }
        id = found->second;
    }
    const auto at = draws_from(r, id);
    return at != r.draws.end() && (*at)->id == id ? *at : nullptr;
}

/** Points a name at a draw. */
uint64_t name_draw(uint64_t name, uint64_t id) {
    if (id == 0) {
        return 0;
    }
    auto &r = registry();
    std::lock_guard guard(r.lock);
    r.named.insert_or_assign(name, id);
    return name;
}

/** Reads the id the next draw will take. */
uint64_t next_draw_id() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.next_id;
}

/** Frees the draws of a kind below a mark. A draw of another kind stays, however old, and the freed
 *  ones leave nothing behind for a later release to walk. */
void release_draws_before(uint64_t mark, DrawKind kind) {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    const auto below = draws_from(r, mark);
    const auto freed =
        std::remove_if(r.draws.begin(), below, [kind](const auto &d) { return d->kind == kind; });
    r.draws.erase(freed, below);
}

/** Counts the draws still kept. */
size_t draw_count() {
    auto &r = registry();
    std::lock_guard guard(r.lock);
    return r.draws.size();
}
} // namespace dfs::renderer
