// SPDX-License-Identifier: GPL-3.0-or-later
// Texture sampling at a texel position and level of detail, internal to shim/gs.
#pragma once
#include "gs/gs_draw_tex.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace dfs::gs_draw {
/** Samples an 8 bit indexed texture bilinearly with every address taken from the column and row
 * tables of a repeating level. */
DFS_FORCE_INLINE __m128 linear8_repeat_precomputed(const uint8_t *DFS_RESTRICT base8,
                                                   const uint16_t *DFS_RESTRICT cols,
                                                   const uint16_t *DFS_RESTRICT rhi,
                                                   const __m128 *DFS_RESTRICT palette_f, int x0,
                                                   int x1, int y0, int y1, float fu, float fv,
                                                   uint64_t &samples) {
    samples += 4;
    if (fu == 0.f || fv == 0.f) [[unlikely]] {
        const uint32_t c0 = cols[x0];
        const uint32_t r0_hi = rhi[y0], r0_sw = kLinear8RowSw[y0 & 63];
        const auto first = palette_f[base8[(c0 + r0_hi) ^ r0_sw]];
        const float fraction = fu + fv;
        if (!fraction)
            return first;
        const uint32_t c1 = fu ? cols[x1] : c0;
        const int yy1 = fv ? y1 : y0;
        const auto second = palette_f[base8[(c1 + rhi[yy1]) ^ kLinear8RowSw[yy1 & 63]]];
        return linear2_f(first, second, fraction);
    }
    const uint32_t a = cols[x0];
    const uint32_t b = cols[x1];
    const uint32_t c_hi = rhi[y0], c_sw = kLinear8RowSw[y0 & 63];
    const uint32_t d_hi = rhi[y1], d_sw = kLinear8RowSw[y1 & 63];
    return bilinear_f(palette_f[base8[(a + c_hi) ^ c_sw]], palette_f[base8[(b + c_hi) ^ c_sw]],
                      palette_f[base8[(a + d_hi) ^ d_sw]], palette_f[base8[(b + d_hi) ^ d_sw]], fu,
                      fv);
}

/** Samples one repeating 8 bit level at a texel position, which picks the four taps and their
 * fractions. */
DFS_FORCE_INLINE __m128 linear8_repeat_level(const TexLevel &l,
                                             const __m128 *DFS_RESTRICT palette_f, float s, float t,
                                             uint64_t &samples) {
    const __m128 st = _mm_sub_ps(_mm_set_ps(0.f, 0.f, t, s), _mm_set1_ps(0.5f));
    const __m128 fl = _mm_floor_ps(st);
    const __m128 frac = _mm_sub_ps(st, fl);
    const __m128i xy = _mm_cvttps_epi32(fl);
    const int x = _mm_cvtsi128_si32(xy);
    const int y = _mm_extract_epi32(xy, 1);
    const float fu = _mm_cvtss_f32(frac);
    const float fv = _mm_cvtss_f32(_mm_shuffle_ps(frac, frac, 1));
    const uint8_t *DFS_RESTRICT const base8 =
        reinterpret_cast<const uint8_t *>(gs_vram) + l.tbp_bytes;
    return linear8_repeat_precomputed(base8, l.col_lut, l.row_hi_lut, palette_f, x & l.mask_u,
                                      (x + 1) & l.mask_u, y & l.mask_v, (y + 1) & l.mask_v, fu, fv,
                                      samples);
}

/** Samples one 8 bit level bilinearly for any wrap mode, through the fast tables when the level
 * repeats. */
inline __m128 linear8_level(const Tex &tex, const TexLevel &l, const __m128 *DFS_RESTRICT palette_f,
                            float s, float t, uint64_t &samples) {
    if (tex.wms == 0 && tex.wmt == 0 && l.fast_repeat) [[likely]] {
        return linear8_repeat_level(l, palette_f, s, t, samples);
    }
    const __m128 st = _mm_sub_ps(_mm_set_ps(0.f, 0.f, t, s), _mm_set1_ps(0.5f));
    const __m128 fl = _mm_floor_ps(st);
    const __m128 frac = _mm_sub_ps(st, fl);
    const __m128i xy = _mm_cvttps_epi32(fl);
    const int x = _mm_cvtsi128_si32(xy);
    const int y = _mm_extract_epi32(xy, 1);
    const float fu = _mm_cvtss_f32(frac);
    const float fv = _mm_cvtss_f32(_mm_shuffle_ps(frac, frac, 1));
    samples += 4;
    const auto *vram8 = reinterpret_cast<const uint8_t *>(gs_vram);
    if (tex.wms == 0 && tex.wmt == 0) {
        if (fu == 0 || fv == 0) [[unlikely]] {
            const int x0 = x & l.mask_u, y0 = y & l.mask_v;
            const uint32_t c0 =
                l.w <= 128 ? kLinear8Cols[x0] : (((x0 >> 7) << 13) + kLinear8Cols[x0 & 127]);
            const uint32_t r0 =
                l.tbp_bytes + (l.h <= 64 ? kLinear8Rows[y0]
                                         : ((y0 >> 6) * l.page_row_stride + kLinear8Rows[y0 & 63]));
            const auto first = index8_f(palette_f, c0, r0);
            const float fraction = fu + fv;
            if (!fraction)
                return first;
            uint32_t c1 = c0, r1 = r0;
            if (fu) {
                const int x1 = (x + 1) & l.mask_u;
                c1 = l.w <= 128 ? kLinear8Cols[x1] : (((x1 >> 7) << 13) + kLinear8Cols[x1 & 127]);
            }
            if (fv) {
                const int y1 = (y + 1) & l.mask_v;
                r1 = l.tbp_bytes + (l.h <= 64
                                        ? kLinear8Rows[y1]
                                        : ((y1 >> 6) * l.page_row_stride + kLinear8Rows[y1 & 63]));
            }
            return linear2_f(first, index8_f(palette_f, c1, r1), fraction);
        }
        const int x0 = x & l.mask_u, x1 = (x + 1) & l.mask_u;
        const int y0 = y & l.mask_v, y1 = (y + 1) & l.mask_v;
        uint32_t a, b, c, d;
        if (l.w <= 128) {
            a = kLinear8Cols[x0];
            b = kLinear8Cols[x1];
        } else {
            a = ((x0 >> 7) << 13) + kLinear8Cols[x0 & 127];
            b = ((x1 >> 7) << 13) + kLinear8Cols[x1 & 127];
        }
        if (l.h <= 64) {
            c = l.tbp_bytes + kLinear8Rows[y0];
            d = l.tbp_bytes + kLinear8Rows[y1];
        } else {
            c = l.tbp_bytes + (y0 >> 6) * l.page_row_stride + kLinear8Rows[y0 & 63];
            d = l.tbp_bytes + (y1 >> 6) * l.page_row_stride + kLinear8Rows[y1 & 63];
        }
        const uint32_t c_hi = c & ~32u, c_sw = c & 32u;
        const uint32_t d_hi = d & ~32u, d_sw = d & 32u;
        return bilinear_f(palette_f[vram8[((a + c_hi) ^ c_sw) & 0x3fffffu]],
                          palette_f[vram8[((b + c_hi) ^ c_sw) & 0x3fffffu]],
                          palette_f[vram8[((a + d_hi) ^ d_sw) & 0x3fffffu]],
                          palette_f[vram8[((b + d_hi) ^ d_sw) & 0x3fffffu]], fu, fv);
    }
    auto col = [&](int u) {
        u = wrap1(u, tex.wms, l.w, l.minu, l.maxu);
        return ((u >> 7) << 13) + kLinear8Cols[u & 127];
    };
    auto row = [&](int v) {
        v = wrap1(v, tex.wmt, l.h, l.minv, l.maxv);
        return l.tbp_bytes + (v >> 6) * l.page_row_stride + kLinear8Rows[v & 63];
    };
    if (fu == 0 || fv == 0) [[unlikely]] {
        const uint32_t c0 = col(x);
        const uint32_t r0 = row(y);
        const auto first = index8_f(palette_f, c0, r0);
        const float fraction = fu + fv;
        if (!fraction)
            return first;
        const auto second =
            index8_f(palette_f, fu ? uint32_t(col(x + 1)) : c0, fv ? row(y + 1) : r0);
        return linear2_f(first, second, fraction);
    }
    const auto a = col(x), b = col(x + 1);
    const auto c = row(y), d = row(y + 1);
    const uint32_t c_hi = c & ~32u, c_sw = c & 32u;
    const uint32_t d_hi = d & ~32u, d_sw = d & 32u;
    return bilinear_f(palette_f[vram8[((a + c_hi) ^ c_sw) & 0x3fffffu]],
                      palette_f[vram8[((b + c_hi) ^ c_sw) & 0x3fffffu]],
                      palette_f[vram8[((a + d_hi) ^ d_sw) & 0x3fffffu]],
                      palette_f[vram8[((b + d_hi) ^ d_sw) & 0x3fffffu]], fu, fv);
}

inline constexpr float kMipScale[7] = {1.0f, 0.5f, 0.25f, 0.125f, 0.0625f, 0.03125f, 0.015625f};

/** Samples one mip level, nearest or bilinear, and returns its four channels. */
inline void sample_level(const Tex &t, int index, bool linear, float u, float v, float &r, float &g,
                         float &b, float &a) {
    const TexLevel &level = t.levels[index];
    const float scale = kMipScale[index];
    u *= scale;
    v *= scale;
    if (!linear) {
        uint32_t c = texel(t, level, (int)std::floor(u), (int)std::floor(v));
        r = c & 255;
        g = (c >> 8) & 255;
        b = (c >> 16) & 255;
        a = c >> 24;
        return;
    }
    if (t.psm == PSMT8 && t.cps == PSMCT32 && !t.lifted) {
        float rgba[4];
        _mm_storeu_ps(rgba, linear8_level(t, level, t.palette_f, u, v, g_texture_samples));
        r = rgba[0];
        g = rgba[1];
        b = rgba[2];
        a = rgba[3];
        return;
    }
    float uu = u - 0.5f, vv = v - 0.5f;
    int u0 = fast_floor(uu), v0 = fast_floor(vv);
    float fu = uu - u0, fv = vv - v0;
    // Preserve the logical sample count even when taps have zero weight.
    if (fu == 0 || fv == 0) {
        const auto first = texel(t, level, u0, v0);
        const float fraction = fu + fv;
        const auto second = fraction ? texel(t, level, u0 + (fu != 0), v0 + (fv != 0)) : first;
        g_texture_samples += fraction ? 2 : 3;
        float rgba[4];
        _mm_storeu_ps(rgba, linear2(first, second, fraction));
        r = rgba[0];
        g = rgba[1];
        b = rgba[2];
        a = rgba[3];
        return;
    }
    // Wrap each axis once per pair of taps.
    uint32_t c00, c10, c01, c11;
    if (t.psm == PSMCT32 && !t.lifted) {
        const int x0 = wrap1(u0, t.wms, level.w, level.minu, level.maxu);
        const int x1 = wrap1(u0 + 1, t.wms, level.w, level.minu, level.maxu);
        const int y0 = wrap1(v0, t.wmt, level.h, level.minv, level.maxv);
        const int y1 = wrap1(v0 + 1, t.wmt, level.h, level.minv, level.maxv);
        auto read = [&](int x, int y) { return gs_vram[gs_word32(level.tbp, level.tbw, x, y)]; };
        c00 = read(x0, y0);
        c10 = read(x1, y0);
        c01 = read(x0, y1);
        c11 = read(x1, y1);
        g_texture_samples += 4;
    } else {
        c00 = texel(t, level, u0, v0);
        c10 = texel(t, level, u0 + 1, v0);
        c01 = texel(t, level, u0, v0 + 1);
        c11 = texel(t, level, u0 + 1, v0 + 1);
    }
    float rgba[4];
    _mm_storeu_ps(rgba, bilinear(c00, c10, c01, c11, fu, fv));
    r = rgba[0];
    g = rgba[1];
    b = rgba[2];
    a = rgba[3];
}

/** Approximates the base 2 logarithm of a float's magnitude from its exponent and mantissa bits. */
inline float fast_log2_abs(float q) {
    uint32_t bits = 0;
    std::memcpy(&bits, &q, 4);
    bits &= 0x7FFFFFFFu;
    const int exp = static_cast<int>(bits >> 23) - 127;
    const uint32_t mant = (bits & 0x7FFFFFu) | 0x3F800000u;
    float m = 1.0f;
    std::memcpy(&m, &mant, 4);
    return static_cast<float>(exp) + (m - 1.0f) * (1.3465552f - 0.3465552f * m);
}

/** Computes the level of detail of a pixel from its Q, or gives the fixed bias when the texture
 * does not select by Q. */
inline float texture_lod(const Tex &t, float q, bool uv) {
    if (t.single_filter || uv || t.fixed_lod || !std::isfinite(q))
        return t.lod_bias;
    if (q == 0)
        return std::numeric_limits<float>::infinity();
    return t.lod_bias - t.lod_scale * fast_log2_abs(q);
}

/** Samples a texture at a texel position and level of detail, blending between mip levels as TEX1
 * asks. */
inline void sample(const Tex &t, float u, float v, float lod, float &r, float &g, float &b,
                   float &a) {
    if (!std::isfinite(u) || !std::isfinite(v)) {
        r = g = b = a = 0;
        return;
    }
    // Keep the conversion to integer defined for oversized ST/Q values.
    u = std::clamp(u, -1073741824.0f, 1073741824.0f);
    v = std::clamp(v, -1073741824.0f, 1073741824.0f);
    if (t.single_filter) {
        sample_level(t, 0, t.mag_linear, u, v, r, g, b, a);
        return;
    }
    if (lod <= 0) {
        sample_level(t, 0, t.mag_linear, u, v, r, g, b, a);
        return;
    }
    if (t.min_filter < 2 || t.min_filter > 5) {
        sample_level(t, 0, t.min_filter == 1, u, v, r, g, b, a);
        return;
    }
    lod = std::min(lod, static_cast<float>(t.max_level));
    const bool linear = t.min_filter >= 4;
    const bool interpolate = t.min_filter & 1;
    const int level = static_cast<int>(lod + (interpolate ? 0.0f : 0.5f));
    sample_level(t, level, linear, u, v, r, g, b, a);
    const float fraction = lod - level;
    if (interpolate && fraction > 0) {
        float rr, gg, bb, aa;
        sample_level(t, level + 1, linear, u, v, rr, gg, bb, aa);
        r += fraction * (rr - r);
        g += fraction * (gg - g);
        b += fraction * (bb - b);
        a += fraction * (aa - a);
    }
}
} // namespace dfs::gs_draw
