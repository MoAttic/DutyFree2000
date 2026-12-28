// SPDX-License-Identifier: GPL-3.0-or-later
// The albedo textures of a level, decoded from the disc for a renderer, and the file that holds
// them: levels/levelN.albedo.bin. The file is little endian: the magic "DFAL", the version 1, the
// count of textures, then for each texture its material number, sampler flags, width, height and
// width times height RGBA8 texels, rows in the order of the disc. Both sides are powers of two, so
// uv1 of the light scene samples a texture as it is: 1.0 spans its width or height.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

/** How a texture is sampled. */
enum SamplerFlag : uint32_t {
    kClampS = 1u << 0,
    kClampT = 1u << 1,
    kNearest = 1u << 2,
};

/** One decoded texture. alpha is 255 where the disc texture is opaque. */
struct AlbedoTexture {
    uint32_t material = 0;
    uint32_t flags = 0; /**< SamplerFlag bits. */
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;
};

/**
 * Decodes the largest level of a QPM texture to RGBA8, padded to powers of two by repeating its
 * last column and row. Throws std::runtime_error when the bytes are no texture.
 */
AlbedoTexture decode_albedo(std::span<const uint8_t> qpm);

/**
 * The textures of an albedo file. Throws std::runtime_error when the bytes are no such file.
 */
std::vector<AlbedoTexture> read_albedo(std::span<const uint8_t> file);

/** The bytes of an albedo file of these textures. */
std::vector<uint8_t> encode_albedo(std::span<const AlbedoTexture> textures);

} // namespace df::level
