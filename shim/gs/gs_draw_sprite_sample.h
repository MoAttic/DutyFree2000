// SPDX-License-Identifier: GPL-3.0-or-later
// The palette expansion, the lifted and indexed samplers and the source only color write
// that the span and sprite paths share, internal to shim/gs.
#pragma once
#include "gs/gs_draw_shade.h"

namespace dfs::gs_draw {
/** Expands the CLUT of an indexed texture to 32 bit colors when its entries are not already
 * RGBA8888. */
inline const uint32_t *sprite_palette(const Tex &tex, uint32_t *expanded) {
    if (tex.cps == PSMCT32)
        return tex.palette;
    const int entries = tex.psm == PSMT8 ? 256 : 16;
    for (int i = 0; i < entries; ++i)
        expanded[i] = texture_color(tex, i);
    return expanded;
}

/** Expands the CLUT of an indexed texture to float vectors and reports whether every entry has an
 * alpha of 128. */
inline const __m128 *sprite_palette_f(const Tex &tex, __m128 *expanded, bool *alpha128 = nullptr) {
    if (tex.cps == PSMCT32) {
        if (alpha128)
            *alpha128 = tex.palette_alpha128;
        return tex.palette_f;
    }
    const int entries = tex.psm == PSMT8 ? 256 : 16;
    uint32_t diff = 0;
    for (int i = 0; i < entries; ++i) {
        const uint32_t rgba = texture_color(tex, i);
        diff |= (rgba & 0xFF000000u) ^ 0x80000000u;
        expanded[i] = channels(rgba);
    }
    if (alpha128)
        *alpha128 = (diff == 0u);
    return expanded;
}

/** Samples one level of an 8 bit texture, through the repeat fast path when the level allows it. */
DFS_FORCE_INLINE __m128 sample_linear8_level(const Tex &tex, int idx,
                                             const __m128 *DFS_RESTRICT palette_f, float u, float v,
                                             uint64_t &samples) {
    const TexLevel &l = tex.levels[idx];
    if (tex.wms == 0 && tex.wmt == 0 && l.fast_repeat) [[likely]]
        return linear8_repeat_level(l, palette_f, u, v, samples);
    return linear8_level(tex, l, palette_f, u, v, samples);
}

/** Reads one bilinear tap set straight from the linear texels of a lifted level. The wrap modes are
 * repeat and clamp, so every tap lands inside the lift and no swizzle address is built. */
DFS_FORCE_INLINE __m128 sample_lifted_level(const Tex &tex, const TexLevel &l, float u, float v,
                                            uint64_t &samples) {
    const float uu = u - 0.5f, vv = v - 0.5f;
    const int u0 = fast_floor(uu), v0 = fast_floor(vv);
    const float fu = uu - u0, fv = vv - v0;
    const int x0 = wrap1(u0, tex.wms, l.w, l.minu, l.maxu);
    const int y0 = wrap1(v0, tex.wmt, l.h, l.minv, l.maxv);
    const uint32_t *DFS_RESTRICT const texels = l.lift;
    if (fu == 0 || fv == 0) [[unlikely]] {
        const float fraction = fu + fv;
        const uint32_t first = texels[static_cast<size_t>(y0) * l.w + x0];
        samples += fraction ? 2 : 3;
        if (!fraction)
            return channels(first);
        const int x1 = fu != 0 ? wrap1(u0 + 1, tex.wms, l.w, l.minu, l.maxu) : x0;
        const int y1 = fv != 0 ? wrap1(v0 + 1, tex.wmt, l.h, l.minv, l.maxv) : y0;
        return linear2(first, texels[static_cast<size_t>(y1) * l.w + x1], fraction);
    }
    const int x1 = wrap1(u0 + 1, tex.wms, l.w, l.minu, l.maxu);
    const int y1 = wrap1(v0 + 1, tex.wmt, l.h, l.minv, l.maxv);
    const size_t row0 = static_cast<size_t>(y0) * l.w, row1 = static_cast<size_t>(y1) * l.w;
    samples += 4;
    return bilinear(texels[row0 + x0], texels[row0 + x1], texels[row1 + x0], texels[row1 + x1], fu,
                    fv);
}

/** Samples a lifted texture at a texel position, picking and blending the mip levels. */
DFS_FORCE_INLINE __m128 sample_lifted_uv(const Tex &tex, float u, float v, float q, bool uv,
                                         uint64_t &samples) {
    if (tex.single_filter)
        return sample_lifted_level(tex, tex.levels[0], u, v, samples);
    const float lod = texture_lod(tex, q, uv);
    if (lod <= 0)
        return sample_lifted_level(tex, tex.levels[0], u, v, samples);
    const float clod = std::min(lod, static_cast<float>(tex.max_level));
    const bool interpolate = tex.min_filter & 1;
    const int level = static_cast<int>(clod + (interpolate ? 0.0f : 0.5f));
    const float scale = kMipScale[level];
    auto rgba = sample_lifted_level(tex, tex.levels[level], u * scale, v * scale, samples);
    const float fraction = clod - level;
    if (interpolate && fraction > 0) {
        const float next_scale = kMipScale[level + 1];
        const auto next = sample_lifted_level(tex, tex.levels[level + 1], u * next_scale,
                                              v * next_scale, samples);
        rgba = _mm_add_ps(rgba, _mm_mul_ps(_mm_set1_ps(fraction), _mm_sub_ps(next, rgba)));
    }
    return rgba;
}

/** Samples an 8 bit texture at a texel position, picking and blending the mip levels. */
DFS_FORCE_INLINE __m128 sample_linear8_uv(const Tex &tex, const __m128 *DFS_RESTRICT palette_f,
                                          float u, float v, float q, bool uv, uint64_t &samples) {
    if (!std::isfinite(u) || !std::isfinite(v)) [[unlikely]]
        return _mm_setzero_ps();
    u = std::clamp(u, -1073741824.0f, 1073741824.0f);
    v = std::clamp(v, -1073741824.0f, 1073741824.0f);
    if (tex.lifted)
        return sample_lifted_uv(tex, u, v, q, uv, samples);
    if (tex.single_filter)
        return sample_linear8_level(tex, 0, palette_f, u, v, samples);
    const float lod = texture_lod(tex, q, uv);
    if (lod <= 0)
        return sample_linear8_level(tex, 0, palette_f, u, v, samples);
    const float clod = std::min(lod, static_cast<float>(tex.max_level));
    const bool interpolate = tex.min_filter & 1;
    const int level = static_cast<int>(clod + (interpolate ? 0.0f : 0.5f));
    const float scale = kMipScale[level];
    auto rgba = sample_linear8_level(tex, level, palette_f, u * scale, v * scale, samples);
    const float fraction = clod - level;
    if (interpolate && fraction > 0) {
        const float next_scale = kMipScale[level + 1];
        const auto next = sample_linear8_level(tex, level + 1, palette_f, u * next_scale,
                                               v * next_scale, samples);
        rgba = _mm_add_ps(rgba, _mm_mul_ps(_mm_set1_ps(fraction), _mm_sub_ps(next, rgba)));
    }
    return rgba;
}

/** Samples an 8 bit texture from ST and Q, applying the perspective divide first. */
DFS_FORCE_INLINE __m128 sample_linear8(const Tex &tex, const __m128 *DFS_RESTRICT palette_f,
                                       float s, float t, float q, bool uv, uint64_t &samples) {
    float u = s, v = t;
    if (!uv) {
        const float iq = inverse_q(q);
        u = s * iq * tex.levels[0].w;
        v = t * iq * tex.levels[0].h;
    }
    return sample_linear8_uv(tex, palette_f, u, v, q, uv, samples);
}

/** Writes a source only blended pixel to a 16 bit frame. */
DFS_FORCE_INLINE void write_source_only_half16(uint16_t *DFS_RESTRICT vram16, uint32_t fhalf,
                                               __m128 source, bool unit_alpha = false) {
    const auto alpha = _mm_cvttps_epi32(source);
    auto result = alpha;
    if (!unit_alpha) {
        const auto weight =
            _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(alpha, 0xff)), _mm_set1_ps(1.f / 128));
        result = _mm_blend_epi16(_mm_cvttps_epi32(_mm_mul_ps(source, weight)), alpha, 0xc0);
    }
    const auto halves = _mm_packs_epi32(result, result);
    const uint32_t rgba = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
    vram16[fhalf] = static_cast<uint16_t>(pack_rgba16(rgba));
}

/** Writes a source only blended pixel to a frame of either depth, with dither and clamp. */
template <bool Frame16, bool FastNoDither = false>
DFS_FORCE_INLINE void write_source_only(const Target &t, const Scanline &line, int x,
                                        const __m128i *DFS_RESTRICT dither_vec,
                                        uint16_t *DFS_RESTRICT vram16, __m128 source) {
    const auto alpha = _mm_cvttps_epi32(source);
    const auto weight =
        _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(alpha, 0xff)), _mm_set1_ps(1.f / 128));
    auto result = _mm_cvttps_epi32(_mm_mul_ps(source, weight));
    if constexpr (!FastNoDither) {
        if (t.dither)
            result = _mm_add_epi32(result, dither_vec[x & 3]);
        if (!t.colclamp)
            result = _mm_and_si128(result, _mm_set1_epi32(255));
    }
    result = _mm_blend_epi16(result, alpha, 0xc0);
    const auto halves = _mm_packs_epi32(result, result);
    uint32_t rgba = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
    if constexpr (!FastNoDither) {
        if (t.fba)
            rgba |= 0x80000000u;
    }
    if constexpr (Frame16) {
        vram16[line.frame.half_at(x)] = static_cast<uint16_t>(pack_rgba16(rgba));
    } else {
        (void)vram16;
        gs_vram[line.frame.word_at(x)] = rgba;
    }
}

} // namespace dfs::gs_draw
