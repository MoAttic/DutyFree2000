// SPDX-License-Identifier: GPL-3.0-or-later
// The texture description of a draw and the decode of one texel, internal to shim/gs.
#pragma once
#include "gs/gs_draw_state.h"
#include "renderer/r_native.h"

namespace dfs::gs_draw {
/** One mip level of a texture: where it sits in local memory, its size, its wrap limits and the
 * registry handle of its lift, which is the registry's no texture handle until it lifted. */
struct TexLevel {
    uint32_t tbp, tbw;
    int w, h;
    int minu, maxu, minv, maxv;
    dfs::renderer::TextureHandle handle;
};

/** The decoded TEX0, TEX1, CLAMP and TEXA state of the context a textured draw reads, with up to
 * seven mip levels. */
struct Tex {
    TexLevel levels[kMipLevels];
    int psm, cps, wms, wmt, tfx;
    const uint32_t *palette;
    uint64_t palette_hash;
    bool tcc, mag_linear;
    int min_filter, max_level;
    float lod_bias;
    uint32_t ta0, ta1;
    bool aem;
};

/** Turns a raw texel or palette index into RGBA, applying the alpha rules of the formats that carry
 * less than 8 bits of alpha. */
inline uint32_t texture_color(const Tex &t, uint32_t px) {
    uint32_t c = t.palette ? t.palette[px] : to_rgba(t.psm, px);
    // alpha of the formats that carry less than 8 bits of it
    int cps = t.cps;
    if (cps == PSMCT24 || cps == PSMCT16 || cps == PSMCT16S) {
        uint32_t a8;
        if (cps == PSMCT24) {
            a8 = t.ta0;
        } else {
            a8 = (c >> kAlphaTopBit) ? t.ta1 : t.ta0;
        }
        if (t.aem && (cps == PSMCT24 ? (c & kRgbMask) == 0 : c == 0)) {
            a8 = 0;
        }
        c = (c & kRgbMask) | a8 << kAlphaShift;
    }
    return c;
}
} // namespace dfs::gs_draw
