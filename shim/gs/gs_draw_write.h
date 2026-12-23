// SPDX-License-Identifier: GPL-3.0-or-later
// The color write of the simple draw paths, internal to shim/gs.
#pragma once
#include "gs/gs_draw_shade.h"

namespace dfs::gs_draw {
/** Writes a shaded color to the frame through the alpha test, the blend, the dither and the format
 * packing, for the simple draw paths. */
template <bool Blend16 = false, bool MaskDepth = false>
inline void write_color(const Target &t, const Scanline &line, int x, int y, uint32_t z,
                        __m128 source) {
    const auto alpha = _mm_cvttps_epi32(source);
    if (!Blend16 && t.ate && !atest(t.atst, _mm_extract_epi32(alpha, 3), t.aref)) {
        ++g_atest_fail;
        return;
    }
    if constexpr (Blend16) {
        uint16_t *DFS_RESTRICT const vram16 = vram16_ptr();
        const uint32_t fhalf = line.frame.half_at(x);
        const uint32_t dst = vram16[fhalf];
        const auto color = channels(to_rgba(PSMCT16, dst));
        const auto weight =
            _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(alpha, 0xff)), _mm_set1_ps(1.f / 128));
        const auto delta = t.ab_b == 1 ? _mm_sub_ps(source, color) : source;
        auto result = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(delta, weight), color));
        if (t.dither)
            result = _mm_add_epi32(result, _mm_set1_epi32(t.dither_matrix[y & 3][x & 3]));
        if (!t.colclamp)
            result = _mm_and_si128(result, _mm_set1_epi32(255));
        result = _mm_blend_epi16(result, alpha, 0xc0);
        auto halves = _mm_packs_epi32(result, result);
        uint32_t rgba = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
        if (t.fba)
            rgba |= 0x80000000u;
        vram16[fhalf] = static_cast<uint16_t>(pack_rgba16(rgba));
        if (!MaskDepth && !t.zmsk)
            store_pixel(line.depth.at(x), z);
        return;
    }
    const auto loc = line.frame.at(x);
    auto result = alpha;
    const int format = t.fpsm;
    if (t.abe) {
        const uint32_t dst = (gs_vram[loc.word] >> loc.shift) & loc.mask;
        const auto color = channels(to_rgba(format, dst));
        const auto weight =
            _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(alpha, 0xff)), _mm_set1_ps(1.f / 128));
        const auto delta = t.ab_b == 1 ? _mm_sub_ps(source, color) : source;
        result = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(delta, weight), color));
        ++g_blended;
    }
    if (t.dither)
        result = _mm_add_epi32(result, _mm_set1_epi32(t.dither_matrix[y & 3][x & 3]));
    if (!t.colclamp)
        result = _mm_and_si128(result, _mm_set1_epi32(255));
    result = _mm_blend_epi16(result, alpha, 0xc0);
    auto halves = _mm_packs_epi32(result, result);
    uint32_t rgba = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
    if (t.fba)
        rgba |= 0x80000000u;
    if (format == PSMCT16 || format == PSMCT16S) {
        vram16_ptr()[line.frame.half_at(x)] = static_cast<uint16_t>(pack_rgba16(rgba));
    } else if (format == PSMCT32) {
        gs_vram[loc.word] = rgba;
    } else {
        store_pixel(loc, from_rgba(format, rgba));
    }
    if (!MaskDepth && !t.zmsk)
        store_pixel(line.depth.at(x), z);
    ++gs_pixels_drawn;
}
} // namespace dfs::gs_draw
