// SPDX-License-Identifier: GPL-3.0-or-later
// The native renderer seam, Quake 3 style. Textures and materials register once, draws are
// submitted every frame and drawn in order with what the guest draws. Nothing here has a fixed
// count: storage grows with use. Handles stay valid until registry_clear. Thread safe.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dfs::renderer {
using TextureHandle = uint32_t;
using MaterialHandle = uint32_t;
inline constexpr TextureHandle kNoTexture = UINT32_MAX;
inline constexpr MaterialHandle kNoMaterial = UINT32_MAX;

struct Texture {
    uint32_t width = 0, height = 0;
    std::vector<uint32_t> texels; // 0xAABBGGRR, row 0 on top
};

enum class Blend : uint8_t { Opaque, Alpha, Add };
enum class Filter : uint8_t { Nearest, Linear };
enum class Wrap : uint8_t { Clamp, Repeat };

struct MaterialDef {
    TextureHandle texture = kNoTexture; // kNoTexture draws untextured
    Blend blend = Blend::Opaque;
    Filter filter = Filter::Nearest;
    Wrap wrap = Wrap::Clamp;
    bool depth_test = false;
    bool depth_write = false;
    bool operator==(const MaterialDef &) const = default;
};

// Copies the texels. Equal size and content register once: a 64 bit content hash finds the first
// handle and a byte compare confirms it. kNoTexture for an empty size or a texel count that does
// not match.
TextureHandle register_texture(uint32_t width, uint32_t height, std::span<const uint32_t> texels);
const Texture *texture(TextureHandle handle);
// Equal definitions register once. kNoMaterial when the texture handle is not registered.
MaterialHandle register_material(const MaterialDef &def);
const MaterialDef *material(MaterialHandle handle);
size_t texture_count();
size_t material_count();
// Drops every texture, material and draw. Handles from before are dead.
void registry_clear();
// Starts at 1 and grows by one at each registry_clear. A cache of what a handle drew keys on epoch
// and handle, so a handle from before a clear never matches a new texture.
uint64_t registry_epoch();

// A 2D quad for UI and fonts in a design space with the origin at the top left. Source is in texels
// of the material's texture and ignored when it has none.
struct Quad {
    float x = 0, y = 0, width = 0, height = 0;
    float src_x = 0, src_y = 0, src_width = 0, src_height = 0;
    float color[4] = {1, 1, 1, 1};
};

struct NativeDraw {
    uint64_t id = 0;
    MaterialHandle material = kNoMaterial;
    float ref_width = 0, ref_height = 0;
    std::vector<Quad> quads;
};

// Copies the quads into an owned draw and returns its id, which grows by one per draw and is never
// 0. Returns 0 for an unknown material, no quads, or a design space with no area.
uint64_t submit_quads(std::span<const Quad> quads, MaterialHandle material, float ref_width,
                      float ref_height);
const NativeDraw *draw(uint64_t id);
// The id the next draw will take. A caller keeps it as a mark and releases older draws a frame or
// two later.
uint64_t next_draw_id();
// Frees every draw with an id below mark. A replay that names a released id draws nothing.
void release_draws_before(uint64_t mark);
size_t draw_count();
} // namespace dfs::renderer
