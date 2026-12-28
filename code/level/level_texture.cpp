// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_texture.h"
#include "qpm.h"
#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>

namespace df::level {
namespace {

constexpr std::array<uint8_t, 4> kMagic{'D', 'F', 'A', 'L'};
constexpr uint32_t kVersion = 1;
constexpr uint32_t kByteBits = 8;
constexpr uint32_t kWordBytes = 4;
constexpr uint32_t kAlphaChannel = 3;
/** The GS takes this alpha as opaque. */
constexpr uint32_t kOpaqueAlpha = 128;
constexpr uint32_t kByteMax = 255;
/** The widest and tallest texture a file may name, and the flags a texture may carry. */
constexpr uint32_t kMaxSide = 4096;
constexpr uint32_t kAllFlags = kClampS | kClampT | kNearest;

/** Appends a little endian 32 bit word. */
void put_u32(std::vector<uint8_t> &out, uint32_t value) {
    for (uint32_t i = 0; i < kWordBytes; ++i) {
        out.push_back(static_cast<uint8_t>(value >> (i * kByteBits)));
    }
}

/** Writes one texel as RGBA8 with the alpha of the GS scaled to the whole byte. */
void put_texel(const uint8_t *color, uint8_t *out) {
    std::copy_n(color, kAlphaChannel, out);
    const uint32_t alpha = (color[kAlphaChannel] * kByteMax + kOpaqueAlpha / 2) / kOpaqueAlpha;
    out[kAlphaChannel] = static_cast<uint8_t>(std::min(alpha, kByteMax));
}

/** Takes the next bytes of a file. */
std::span<const uint8_t> take(std::span<const uint8_t> &rest, size_t count) {
    if (count > rest.size()) {
        throw std::runtime_error("albedo file ends early");
    }
    const auto taken = rest.first(count);
    rest = rest.subspan(count);
    return taken;
}

/** Takes a little endian 32 bit word. */
uint32_t take_u32(std::span<const uint8_t> &rest) {
    const auto bytes = take(rest, kWordBytes);
    uint32_t value = 0;
    for (uint32_t i = 0; i < kWordBytes; ++i) {
        value |= uint32_t{bytes[i]} << (i * kByteBits);
    }
    return value;
}

/** Says whether a side is one the file may name. */
bool sampled_side(uint32_t side) {
    return std::has_single_bit(side) && side <= kMaxSide;
}

} // namespace

std::vector<AlbedoTexture> read_albedo(std::span<const uint8_t> file) {
    std::span<const uint8_t> rest = file;
    const auto magic = take(rest, kMagic.size());
    if (!std::equal(magic.begin(), magic.end(), kMagic.begin()) || take_u32(rest) != kVersion) {
        throw std::runtime_error("no albedo file of this version");
    }
    std::vector<AlbedoTexture> textures;
    for (uint32_t left = take_u32(rest); left > 0; --left) {
        AlbedoTexture texture;
        texture.material = take_u32(rest);
        texture.flags = take_u32(rest);
        texture.width = take_u32(rest);
        texture.height = take_u32(rest);
        const bool sized = sampled_side(texture.width) && sampled_side(texture.height);
        if (!sized || (texture.flags & ~kAllFlags) != 0) {
            throw std::runtime_error("albedo file holds a texture that cannot be sampled");
        }
        const auto texels =
            take(rest, size_t{texture.width} * texture.height * qpm::kColorBytes);
        texture.rgba.assign(texels.begin(), texels.end());
        textures.push_back(std::move(texture));
    }
    if (!rest.empty()) {
        throw std::runtime_error("albedo file holds more than its textures");
    }
    return textures;
}

AlbedoTexture decode_albedo(std::span<const uint8_t> data) {
    const qpm::Texture source = qpm::parse(data);
    AlbedoTexture texture;
    texture.width = std::bit_ceil(source.width);
    texture.height = std::bit_ceil(source.height);
    texture.rgba.resize(size_t{texture.width} * texture.height * qpm::kColorBytes);
    uint8_t *out = texture.rgba.data();
    for (uint32_t y = 0; y < texture.height; ++y) {
        const size_t row = size_t{std::min(y, source.height - 1)} * source.width;
        for (uint32_t x = 0; x < texture.width; ++x, out += qpm::kColorBytes) {
            const size_t at = row + std::min(x, source.width - 1);
            const uint8_t *color = source.colors
                                       ? &source.palette[source.pixels[at] * qpm::kColorBytes]
                                       : &source.pixels[at * qpm::kColorBytes];
            put_texel(color, out);
        }
    }
    return texture;
}

std::vector<uint8_t> encode_albedo(std::span<const AlbedoTexture> textures) {
    std::vector<uint8_t> out(kMagic.begin(), kMagic.end());
    put_u32(out, kVersion);
    put_u32(out, static_cast<uint32_t>(textures.size()));
    for (const AlbedoTexture &texture : textures) {
        put_u32(out, texture.material);
        put_u32(out, texture.flags);
        put_u32(out, texture.width);
        put_u32(out, texture.height);
        out.insert(out.end(), texture.rgba.begin(), texture.rgba.end());
    }
    return out;
}

} // namespace df::level
