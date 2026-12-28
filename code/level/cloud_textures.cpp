// SPDX-License-Identifier: GPL-3.0-or-later
#include "cloud_textures.h"
#include "qpm.h"
#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>
#include <string>
#include <vector>

namespace df::level {
namespace {
constexpr std::array<const char *, 2> kNames{"textures/misc/clouds.qpm", "textures/misc/back1.qpm"};
/** The most bytes of one of the textures, packed or not. */
constexpr uint32_t kMaxTextureBytes = 4u * 1024u * 1024u;
/** Where the channels of a texel lie, and the alpha byte of a disc color. */
constexpr uint32_t kGreenShiftBits = 8u, kBlueShiftBits = 16u, kAlphaShiftBits = 24u;
constexpr size_t kAlphaByteIndex = 3;

/** The largest level of a texture as the host draws it, seam taken out. */
dfs::sys::CloudTexture decode_layer(std::span<const uint8_t> data) {
    const qpm::Texture source = qpm::parse(data);
    if (!std::has_single_bit(source.width) || !std::has_single_bit(source.height)) {
        throw std::runtime_error("A cloud texture side is no power of two");
    }
    const size_t count = size_t{source.width} * source.height;
    dfs::sys::CloudTexture out{static_cast<int>(source.width), static_cast<int>(source.height),
                               std::vector<uint32_t>(count)};
    std::vector<uint8_t> alpha(count);
    for (size_t at = 0; at < count; ++at) {
        const uint8_t *color = source.colors
                                   ? &source.palette[size_t{source.pixels[at]} * qpm::kColorBytes]
                                   : &source.pixels[at * qpm::kColorBytes];
        out.texels[at] = uint32_t{color[0]} | uint32_t{color[1]} << kGreenShiftBits |
                         uint32_t{color[2]} << kBlueShiftBits;
        alpha[at] = color[kAlphaByteIndex];
    }
    dfs::sys::tile_alpha(alpha, out.width, out.height);
    for (size_t at = 0; at < count; ++at) {
        out.texels[at] |= uint32_t{alpha[at]} << kAlphaShiftBits;
    }
    return out;
}
} // namespace

dfs::sys::CloudPair read_clouds(const p4ck::Reader &read, size_t size) {
    const std::vector<p4ck::Entry> entries = p4ck::directory(read, size);
    dfs::sys::CloudPair out;
    for (size_t i = 0; i < kNames.size(); ++i) {
        const auto found = std::find_if(entries.begin(), entries.end(),
                                        [&](const p4ck::Entry &e) { return e.name == kNames[i]; });
        if (found == entries.end()) {
            throw std::runtime_error(std::string("The pack holds no ") + kNames[i]);
        }
        if (found->stored > kMaxTextureBytes || found->unpacked > kMaxTextureBytes) {
            throw std::runtime_error(std::string("Too large: ") + kNames[i]);
        }
        out[i] = decode_layer(p4ck::unpack(read(found->offset, found->stored), *found));
    }
    return out;
}

} // namespace df::level
