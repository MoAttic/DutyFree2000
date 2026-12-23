// SPDX-License-Identifier: GPL-3.0-or-later
// The texture description of a draw and the texel fetch and filter helpers, internal to
// shim/gs.
#pragma once
#include "gs/gs_draw_state.h"
#include <array>

namespace dfs::gs_draw {
/** One mip level of a texture: where it sits in local memory, its size, its wrap limits and the
 * lookup tables that turn a texel coordinate into a swizzled address. */
struct TexLevel {
    uint32_t tbp, tbw;
    uint32_t tbp_bytes, page_row_stride;
    int w, h;
    int mask_u, mask_v;
    int minu, maxu, minv, maxv;
    const uint16_t *col_lut;
    const uint16_t *row_hi_lut;
    bool fast_repeat;
    const uint32_t *lift; // linear 0xAABBGGRR texels of w by h when lifted, else null
};

/** The decoded TEX0, TEX1, CLAMP and TEXA state of the context a textured draw reads, with up to
 * seven mip levels. */
struct Tex {
    TexLevel levels[7];
    int psm, cps, wms, wmt, tfx;
    const uint32_t *palette;
    const __m128 *palette_f;
    bool palette_alpha128;
    bool lifted; // every level reads its lift, so the swizzled fast paths stay off
    uint64_t palette_hash;
    bool tcc, mag_linear, fixed_lod, single_filter;
    int min_filter, max_level, lod_scale;
    float lod_bias;
    uint32_t ta0, ta1;
    bool aem;
};
/** Applies one axis wrap mode to a texel coordinate: repeat, clamp, region clamp or region repeat.
 */
inline int wrap1(int v, int mode, int size, int minv, int maxv) {
    switch (mode) {
    case 0:
        return v & (size - 1);
    case 1:
        return v < 0 ? 0 : (v > size - 1 ? size - 1 : v);
    case 2:
        return v < minv ? minv : (v > maxv ? maxv : v);
    default:
        return (v & minv) | maxv;
    }
}
/** Turns a raw texel or palette index into RGBA, applying the alpha rules of the formats that carry
 * less than 8 bits of alpha. */
inline uint32_t texture_color(const Tex &t, uint32_t px) {
    uint32_t c = t.palette ? t.palette[px] : to_rgba(t.psm, px);
    // alpha of the formats that carry less than 8 bits of it
    int cps = t.cps;
    if (cps == PSMCT24 || cps == PSMCT16 || cps == PSMCT16S) {
        uint32_t a8;
        if (cps == PSMCT24)
            a8 = t.ta0;
        else
            a8 = (c >> 31) ? t.ta1 : t.ta0;
        if (t.aem && (cps == PSMCT24 ? (c & 0xFFFFFF) == 0 : c == 0))
            a8 = 0;
        c = (c & 0xFFFFFF) | a8 << 24;
    }
    return c;
}
/** Fetches one texel of a level after wrapping, from its lift when it has one and from the swizzled
 * pages otherwise. */
inline uint32_t texel(const Tex &t, const TexLevel &level, int u, int v) {
    u = wrap1(u, t.wms, level.w, level.minu, level.maxu);
    v = wrap1(v, t.wmt, level.h, level.minv, level.maxv);
    ++g_texture_samples;
    if (level.lift && static_cast<unsigned>(u) < static_cast<unsigned>(level.w) &&
        static_cast<unsigned>(v) < static_cast<unsigned>(level.h))
        return level.lift[static_cast<size_t>(v) * level.w + u];
    return texture_color(t, gs_px_read(t.psm, level.tbp, level.tbw, u, v));
}

/** Rounds a float down to an integer with one vector instruction. */
inline int fast_floor(float v) {
    return _mm_cvtss_si32(_mm_floor_ss(_mm_setzero_ps(), _mm_set_ss(v)));
}

/** Blends four texel vectors with the horizontal and vertical fractions. */
DFS_FORCE_INLINE __m128 bilinear_f(__m128 p00, __m128 p10, __m128 p01, __m128 p11, float fu,
                                   float fv) {
    const __m128 vfu = _mm_set1_ps(fu);
    const __m128 top = _mm_add_ps(p00, _mm_mul_ps(_mm_sub_ps(p10, p00), vfu));
    const __m128 bot = _mm_add_ps(p01, _mm_mul_ps(_mm_sub_ps(p11, p01), vfu));
    return _mm_add_ps(top, _mm_mul_ps(_mm_sub_ps(bot, top), _mm_set1_ps(fv)));
}

/** Blends four packed texels with the horizontal and vertical fractions. */
inline __m128 bilinear(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11, float fu, float fv) {
    return bilinear_f(channels(c00), channels(c10), channels(c01), channels(c11), fu, fv);
}

/** Blends two texel vectors by one fraction. */
inline __m128 linear2_f(__m128 first, __m128 second, float fraction) {
    return _mm_add_ps(_mm_mul_ps(first, _mm_set1_ps(1.0f - fraction)),
                      _mm_mul_ps(second, _mm_set1_ps(fraction)));
}

/** Blends two packed texels by one fraction. */
inline __m128 linear2(uint32_t first, uint32_t second, float fraction) {
    return linear2_f(channels(first), channels(second), fraction);
}

// The indexed page repeats every 128 by 64 texels. The GS swaps byte
// bit five between columns, so apply that bit separately from the sum.
inline constexpr auto kLinear8Cols = [] {
    std::array<uint16_t, 128> result{};
    for (int i = 0; i < 128; ++i) {
        auto loc = gs_locate(PSMT8, 0, 0, i, 0);
        result[i] = static_cast<uint16_t>(loc.word * 4 + loc.shift / 8);
    }
    return result;
}();

inline constexpr auto kLinear8Rows = [] {
    std::array<uint16_t, 64> result{};
    for (int i = 0; i < 64; ++i) {
        auto loc = gs_locate(PSMT8, 0, 0, 0, i);
        result[i] = static_cast<uint16_t>(loc.word * 4 + loc.shift / 8);
    }
    return result;
}();

inline constexpr auto kLinear8Cols256 = [] {
    std::array<uint16_t, 256> result{};
    for (int i = 0; i < 256; ++i)
        result[i] = static_cast<uint16_t>(((i >> 7) << 13) + kLinear8Cols[i & 127]);
    return result;
}();

inline constexpr auto kLinear8RowHi = [] {
    std::array<uint16_t, 64> result{};
    for (int i = 0; i < 64; ++i)
        result[i] = static_cast<uint16_t>(kLinear8Rows[i] & ~32u);
    return result;
}();

inline constexpr auto kLinear8RowHi_S1 = [] {
    std::array<uint16_t, 256> result{};
    for (int i = 0; i < 256; ++i)
        result[i] = static_cast<uint16_t>(((i >> 6) << 13) + kLinear8RowHi[i & 63]);
    return result;
}();

inline constexpr auto kLinear8RowHi_S2 = [] {
    std::array<uint16_t, 256> result{};
    for (int i = 0; i < 256; ++i)
        result[i] = static_cast<uint16_t>(((i >> 6) << 14) + kLinear8RowHi[i & 63]);
    return result;
}();

inline constexpr auto kLinear8RowSw = [] {
    std::array<uint8_t, 64> result{};
    for (int i = 0; i < 64; ++i)
        result[i] = static_cast<uint8_t>(kLinear8Rows[i] & 32u);
    return result;
}();

/** Looks up the palette color of the 8 bit texel at a swizzled byte address. */
inline uint32_t index8(const uint32_t *palette, uint32_t col, uint32_t row) {
    const uint32_t byte = ((col + (row & ~32u)) ^ (row & 32u)) & 0x3fffff;
    return palette[reinterpret_cast<const uint8_t *>(gs_vram)[byte]];
}

/** Looks up the palette vector of the 8 bit texel at a swizzled byte address. */
inline __m128 index8_f(const __m128 *palette_f, uint32_t col, uint32_t row) {
    const uint32_t byte = ((col + (row & ~32u)) ^ (row & 32u)) & 0x3fffff;
    return palette_f[reinterpret_cast<const uint8_t *>(gs_vram)[byte]];
}
} // namespace dfs::gs_draw
