// SPDX-License-Identifier: GPL-3.0-or-later
// The sprite rasterizer of the GS drawing backend, with the flat fill, the 16 bit blend and
// the cached tap paths.
#include "gs/gs_draw_setup.h"
#include "gs/gs_draw_sprite_sample.h"
#include "gs/gs_draw_write.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace dfs::gs_draw {
namespace {
/** The two texel offsets and the blend fraction of one axis of a sprite sample. Sprite texture
 * addresses split into axes so that even 4 bit textures reuse the horizontal taps. Colors are never
 * cached across frame buffer writes. */
struct FilterAxis {
    uint32_t lo, hi;
    float fraction;
};

/** Computes the two taps and the fraction of one axis for a texture coordinate. */
template <class Address> FilterAxis filter_axis(float coord, bool linear, Address address) {
    const float center = std::clamp(coord, -1073741824.0f, 1073741824.0f) - (linear ? 0.5f : 0.f);
    const int i = static_cast<int>(std::floor(center));
    const float fraction = linear ? center - i : 0.f;
    const uint32_t lo = address(i);
    return {lo, fraction ? address(i + 1) : lo, fraction};
}

/** Turns a texel location into the byte or nibble offset the sprite readers use. */
inline uint32_t texture_offset(GsPixelLocation loc) {
    // Use byte addresses directly for the frequent 8-bit palette lookup.
    if (loc.mask == 255)
        return 4 * loc.word + loc.shift / 8;
    return 8 * loc.word + loc.shift / 4;
}

/** Reads the taps of a sprite sample and blends them. */
template <class Read> inline __m128 filtered(FilterAxis col, FilterAxis row, Read read) {
    const auto a = read(col.lo, row.lo);
    if (!col.fraction && !row.fraction)
        return channels(a);
    if (!col.fraction || !row.fraction) {
        const float f = col.fraction + row.fraction;
        return _mm_add_ps(_mm_mul_ps(channels(a), _mm_set1_ps(1 - f)),
                          _mm_mul_ps(channels(read(col.hi, row.hi)), _mm_set1_ps(f)));
    }
    return bilinear(a, read(col.hi, row.lo), read(col.lo, row.hi), read(col.hi, row.hi),
                    col.fraction, row.fraction);
}

/** Tells whether the draw state allows the sprite fast paths. */
inline bool simple_sprite(const Target &t) {
    return (t.fpsm == PSMCT16 || t.fpsm == PSMCT32) && !t.fbmask && !t.fge && !t.date &&
           (!t.ate || t.afail == 0) && (!t.zte || t.ztst == 1) && (!t.tme || t.tex.tfx <= 1) &&
           (!t.abe ||
            (!t.pabe && t.ab_a == 0 && (t.ab_b == 1 || t.ab_b == 2) && t.ab_c == 0 && t.ab_d == 1));
}

/** Blends one modulated sprite row onto a 16 bit frame for the Cs*As+Cd and (Cs-Cd)*As+Cd
 * equations. Every state flag is hoisted out of the pixel loop and the math matches write_color
 * operation for operation, so the stored halfword is identical. */
template <bool Sub, bool Clamp, class Fetch>
void blend16_row(const Target &T, const PixelRow &frame, int x0, int x1, int y,
                 const FilterAxis *DFS_RESTRICT taps, FilterAxis row, __m128 modulation,
                 Fetch fetch) {
    static constexpr auto kExpand5 = [] {
        std::array<uint32_t, 32> table{};
        for (uint32_t i = 0; i < 32; ++i)
            table[i] = (i << 3) | (i >> 2);
        return table;
    }();
    uint16_t *DFS_RESTRICT const vram16 = vram16_ptr();
    const uint32_t f_hbase = frame.half_base;
    const uint16_t *DFS_RESTRICT const f_hoff = frame.half_offsets;
    const uint32_t fba_bit = T.fba ? 0x8000u : 0u;
    const bool dither = T.dither;
    const bool row_nearest = !row.fraction;
    alignas(16) __m128i dither_vec[4];
    for (int i = 0; i < 4; ++i)
        dither_vec[i] = _mm_set1_epi32(dither ? T.dither_matrix[y & 3][i] : 0);
    const __m128 v255 = _mm_set1_ps(255.f);
    const __m128 vweight = _mm_set1_ps(1.f / 128);
    const __m128i vmask = _mm_set1_epi32(255);
    const __m128 mod_r = _mm_shuffle_ps(modulation, modulation, 0x00);
    const __m128 mod_g = _mm_shuffle_ps(modulation, modulation, 0x55);
    const __m128 mod_b = _mm_shuffle_ps(modulation, modulation, 0xaa);
    const __m128 mod_a = _mm_shuffle_ps(modulation, modulation, 0xff);
    const __m128i vzero_i = _mm_setzero_si128();
    const __m128i v255_i = _mm_set1_epi32(255);
    // Four pixels at a time with each channel in its own register. Every lane runs the same
    // operations in the same order as the scalar pixel below, so each halfword is identical.
    // A lane whose alpha truncates to zero blends with a weight of zero and stores the
    // destination color with a clear alpha bit, which is also what the scalar shortcut stores.
    int x = x0;
    for (; x + 3 <= x1; x += 4) {
        uint32_t fh[4], dst[4];
        __m128 px[4];
        for (int k = 0; k < 4; ++k) {
            const FilterAxis col = taps[x + k];
            fh[k] = (f_hbase + (((x + k) >> 6) << 12) + f_hoff[(x + k) & 63]) & 0x1fffffu;
            dst[k] = vram16[fh[k]];
            px[k] = (row_nearest && !col.fraction) ? channels(fetch(col.lo, row.lo))
                                                   : filtered(col, row, fetch);
        }
        _MM_TRANSPOSE4_PS(px[0], px[1], px[2], px[3]);
        const __m128 src_r = _mm_min_ps(_mm_mul_ps(px[0], mod_r), v255);
        const __m128 src_g = _mm_min_ps(_mm_mul_ps(px[1], mod_g), v255);
        const __m128 src_b = _mm_min_ps(_mm_mul_ps(px[2], mod_b), v255);
        const __m128 src_a = _mm_min_ps(_mm_mul_ps(px[3], mod_a), v255);
        const __m128i alpha = _mm_cvttps_epi32(src_a);
        if (!dither && _mm_movemask_epi8(_mm_cmpeq_epi32(alpha, vzero_i)) == 0xffff) {
            for (int k = 0; k < 4; ++k)
                vram16[fh[k]] = static_cast<uint16_t>((dst[k] & 0x7fffu) | fba_bit);
            continue;
        }
        const __m128 dst_r =
            _mm_cvtepi32_ps(_mm_setr_epi32(kExpand5[dst[0] & 31], kExpand5[dst[1] & 31],
                                           kExpand5[dst[2] & 31], kExpand5[dst[3] & 31]));
        const __m128 dst_g = _mm_cvtepi32_ps(
            _mm_setr_epi32(kExpand5[(dst[0] >> 5) & 31], kExpand5[(dst[1] >> 5) & 31],
                           kExpand5[(dst[2] >> 5) & 31], kExpand5[(dst[3] >> 5) & 31]));
        const __m128 dst_b = _mm_cvtepi32_ps(
            _mm_setr_epi32(kExpand5[(dst[0] >> 10) & 31], kExpand5[(dst[1] >> 10) & 31],
                           kExpand5[(dst[2] >> 10) & 31], kExpand5[(dst[3] >> 10) & 31]));
        const __m128 weight = _mm_mul_ps(_mm_cvtepi32_ps(alpha), vweight);
        const int *const dm = T.dither_matrix[y & 3];
        const __m128i dv =
            dither ? _mm_setr_epi32(dm[x & 3], dm[(x + 1) & 3], dm[(x + 2) & 3], dm[(x + 3) & 3])
                   : vzero_i;
        const auto blend = [&](__m128 source, __m128 color) {
            const __m128 delta = Sub ? _mm_sub_ps(source, color) : source;
            __m128i result = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(delta, weight), color));
            result = _mm_add_epi32(result, dv);
            if constexpr (Clamp)
                return _mm_min_epi32(_mm_max_epi32(result, vzero_i), v255_i);
            else
                return _mm_and_si128(result, vmask);
        };
        const __m128i r = blend(src_r, dst_r);
        const __m128i g = blend(src_g, dst_g);
        const __m128i b = blend(src_b, dst_b);
        const __m128i a = _mm_min_epi32(_mm_max_epi32(alpha, vzero_i), v255_i);
        __m128i packed = _mm_and_si128(_mm_srli_epi32(r, 3), _mm_set1_epi32(0x1f));
        packed = _mm_or_si128(packed, _mm_slli_epi32(_mm_srli_epi32(g, 3), 5));
        packed = _mm_or_si128(packed, _mm_slli_epi32(_mm_srli_epi32(b, 3), 10));
        packed = _mm_or_si128(packed, _mm_slli_epi32(_mm_srli_epi32(a, 7), 15));
        alignas(16) uint32_t out[4];
        _mm_store_si128(reinterpret_cast<__m128i *>(out), packed);
        for (int k = 0; k < 4; ++k)
            vram16[fh[k]] = static_cast<uint16_t>(out[k] | fba_bit);
    }
    for (; x <= x1; ++x) {
        const FilterAxis col = taps[x];
        const uint32_t fhalf = (f_hbase + ((x >> 6) << 12) + f_hoff[x & 63]) & 0x1fffffu;
        const uint32_t d = vram16[fhalf];
        __m128 sample;
        if (row_nearest && !col.fraction) {
            const uint32_t texel = fetch(col.lo, row.lo);
            // Zero alpha weighs the destination fully, so only the alpha bit can change.
            if (!dither && (texel >> 24) == 0) {
                vram16[fhalf] = static_cast<uint16_t>((d & 0x7fffu) | fba_bit);
                continue;
            }
            sample = channels(texel);
        } else {
            sample = filtered(col, row, fetch);
        }
        const __m128 source = _mm_min_ps(_mm_mul_ps(sample, modulation), v255);
        const __m128i alpha = _mm_cvttps_epi32(source);
        // A source alpha that truncates to zero weighs the destination fully, so the stored
        // halfword keeps its color and only the alpha bit changes, for filtered texels too.
        if (!dither && _mm_extract_epi32(alpha, 3) == 0) {
            vram16[fhalf] = static_cast<uint16_t>((d & 0x7fffu) | fba_bit);
            continue;
        }
        const uint32_t dst_rgba =
            kExpand5[d & 31] | kExpand5[(d >> 5) & 31] << 8 | kExpand5[(d >> 10) & 31] << 16;
        const __m128 color = channels(dst_rgba);
        const __m128 weight = _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(alpha, 0xff)), vweight);
        const __m128 delta = Sub ? _mm_sub_ps(source, color) : source;
        __m128i result = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(delta, weight), color));
        result = _mm_add_epi32(result, dither_vec[x & 3]);
        if constexpr (!Clamp)
            result = _mm_and_si128(result, vmask);
        result = _mm_blend_epi16(result, alpha, 0xc0);
        const __m128i halves = _mm_packs_epi32(result, result);
        const uint32_t rgba = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
        vram16[fhalf] = static_cast<uint16_t>(pack_rgba16(rgba) | fba_bit);
    }
}

/** Fills a row with one pixel. A complete 16 bit block row owns both halves of eight words, so the
 * writes combine only when neither texture nor depth can observe their order. */
void fill_row(const PixelRow &row, int x, int last, uint32_t pixel) {
    gs_pixels_drawn += last - x + 1;
    if (row.format == PSMCT16) {
        uint16_t *const vram16 = vram16_ptr();
        const uint16_t px16 = static_cast<uint16_t>(pixel);
        const uint32_t pair = pixel | (pixel << 16);
        for (; x <= last && (x & 15); ++x)
            vram16[row.half_at(x)] = px16;
        for (; x + 15 <= last; x += 16) {
            auto *dst = gs_vram + row.word_at(x);
            for (int i = 0; i < 16; i += 4)
                dst[i] = dst[i + 1] = pair;
        }
        for (; x <= last; ++x)
            vram16[row.half_at(x)] = px16;
        return;
    }
    for (; x <= last; ++x)
        store_pixel(row.at(x), pixel);
}
} // namespace

/** Draws one sprite through the flat fill, the 16 bit blend, the cached tap and the general shade
 * paths. */
void draw_sprite(const Ctx &c, const Vtx &a, const Vtx &b, bool tme, bool abe, bool fge) {
    Target T = make_target(c, tme, abe, fge);
    float xl = std::min(a.x, b.x), xr = std::max(a.x, b.x), yt = std::min(a.y, b.y),
          yb = std::max(a.y, b.y);
    int x0 = (int)std::ceil(xl - 0.5f), x1 = (int)std::ceil(xr - 0.5f) - 1,
        y0 = (int)std::ceil(yt - 0.5f), y1 = (int)std::ceil(yb - 0.5f) - 1;
    x0 = std::max(x0, T.sx0);
    x1 = std::min(x1, T.sx1);
    y0 = std::max(y0, T.sy0);
    y1 = std::min(y1, T.sy1);
    if (x1 < x0 || y1 < y0)
        return;
    const float dx = b.x - a.x, dy = b.y - a.y;
    // Scissor limits X to 11 bits. Reuse the horizontal interpolation on each row.
    float columns[kGsCoordSpan];
    const float iq = inverse_q(b.q);
    const float lod = tme ? texture_lod(T.tex, b.q, b.uv) : 0;
    const auto &tex = T.tex;
    const auto &level = tex.levels[0];
    const bool linear = tex.single_filter || lod <= 0 ? tex.mag_linear : tex.min_filter == 1;
    const bool indexed = tex.psm == PSMT8 || tex.psm == PSMT4;
    // A lifted texture reads its linear texels, so the row and column taps are plain offsets into
    // the lift and the swizzle is never walked.
    const bool lifted_fast = tme && tex.lifted && level.lift && tex.wms <= 1 && tex.wmt <= 1;
    bool cached =
        tme &&
        (lifted_fast || (!tex.lifted && (indexed || tex.psm == PSMCT32 || tex.psm == PSMCT16))) &&
        (tex.single_filter || lod <= 0 || tex.min_filter < 2);
    const bool simple = simple_sprite(T);
    const uint32_t z = std::min(b.z, T.zmax);
    const bool source_only =
        abe && !T.pabe && T.ab_a == 0 && T.ab_b == 2 && T.ab_c == 0 && T.ab_d == 2;
    if (!tme && !fge && (!abe || source_only) && !T.ate && !T.date && !T.fbmask &&
        (!T.zte || T.ztst == 1) && (T.fpsm == PSMCT16 || T.fpsm == PSMCT32)) {
        const float weight = abe ? b.a / 128.f : 1.f;
        uint32_t pixels[4][4];
        for (int j = 0; j < 4; ++j) {
            for (int i = 0; i < 4; ++i) {
                auto channel = [&](float v) -> uint32_t {
                    const int c = int(v * weight) + T.dither_matrix[j][i];
                    return T.colclamp ? std::clamp(c, 0, 255) : c & 255;
                };
                const uint32_t rgba = channel(b.r) | channel(b.g) << 8 | channel(b.b) << 16 |
                                      uint32_t(b.a) << 24 | (T.fba ? 0x80000000u : 0);
                pixels[j][i] = from_rgba(T.fpsm, rgba);
            }
        }
        if (abe)
            g_blended += (x1 - x0 + 1) * (y1 - y0 + 1);
        const bool f16 = T.fpsm == PSMCT16;
        const bool z16 = T.zpsm == PSMZ16 || T.zpsm == PSMZ16S;
        uint16_t *DFS_RESTRICT const vram16 = vram16_ptr();
        for (int y = y0; y <= y1; ++y) {
            const Scanline line(T, y, !T.zmsk);
            if (!T.dither && T.zmsk) {
                fill_row(line.frame, x0, x1, pixels[0][0]);
                continue;
            }
            gs_pixels_drawn += x1 - x0 + 1;
            const uint32_t *DFS_RESTRICT prow = pixels[y & 3];
            for (int x = x0; x <= x1; ++x) {
                if (f16)
                    vram16[line.frame.half_at(x)] = static_cast<uint16_t>(prow[x & 3]);
                else
                    gs_vram[line.frame.word_at(x)] = prow[x & 3];
                if (!T.zmsk) {
                    if (z16)
                        vram16[line.depth.half_at(x)] = static_cast<uint16_t>(z);
                    else
                        store_pixel(line.depth.at(x), z);
                }
            }
        }
        return;
    }
    const auto color = _mm_set_ps(b.a, b.b, b.g, b.r);
    if (!tme && simple && T.fpsm == PSMCT16 && T.abe && !T.ate && T.zmsk) {
        const auto alpha = _mm_cvttps_epi32(color);
        const auto weight =
            _mm_mul_ps(_mm_cvtepi32_ps(_mm_shuffle_epi32(alpha, 0xff)), _mm_set1_ps(1.f / 128));
        const bool ab_b1 = T.ab_b == 1;
        const bool dither = T.dither, colclamp = T.colclamp, fba = T.fba;
        const int a_clamped = std::clamp(_mm_extract_epi32(alpha, 3), 0, 255);
        const uint16_t a_bit = (fba || (a_clamped & 0x80)) ? 0x8000u : 0u;
        const uint64_t row_px = static_cast<uint64_t>(x1 - x0 + 1);
        uint16_t *DFS_RESTRICT const vram16 = vram16_ptr();
        gs_pixels_drawn += row_px * static_cast<uint64_t>(y1 - y0 + 1);
        g_blended += row_px * static_cast<uint64_t>(y1 - y0 + 1);
        if (!dither) {
            uint16_t lut_r[32], lut_g[32], lut_b[32];
            for (int i = 0; i < 32; ++i) {
                const float d8 = static_cast<float>(expand5(static_cast<uint32_t>(i)));
                const __m128 dst_f = _mm_set1_ps(d8);
                const __m128 delta = ab_b1 ? _mm_sub_ps(color, dst_f) : color;
                auto result = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(delta, weight), dst_f));
                if (!colclamp)
                    result = _mm_and_si128(result, _mm_set1_epi32(255));
                const auto halves = _mm_packs_epi32(result, result);
                const uint32_t rgba = _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
                lut_r[i] = static_cast<uint16_t>(((rgba >> 3) & 0x1Fu) | a_bit);
                lut_g[i] = static_cast<uint16_t>((rgba >> 6) & 0x3E0u);
                lut_b[i] = static_cast<uint16_t>((rgba >> 9) & 0x7C00u);
            }
            for (int y = y0; y <= y1; ++y) {
                const PixelRow frow(PSMCT16, T.fbp, T.fbw, y);
                const uint32_t f_hbase = frow.half_base;
                const uint16_t *DFS_RESTRICT const f_hoff = frow.half_offsets;
                int x = x0;
                for (; x <= x1 && (x & 15); ++x) {
                    const uint32_t fhalf =
                        (f_hbase + ((x >> 6) << 12) + f_hoff[x & 63]) & 0x1fffffu;
                    const uint32_t d = vram16[fhalf];
                    vram16[fhalf] = static_cast<uint16_t>(lut_r[d & 31] | lut_g[(d >> 5) & 31] |
                                                          lut_b[(d >> 10) & 31]);
                }
                for (; x + 15 <= x1; x += 16) {
                    uint32_t *DFS_RESTRICT const dst = gs_vram + frow.word_at(x);
                    auto blend_pair = [&](uint32_t w) -> uint32_t {
                        const uint32_t lo = w & 0xFFFFu;
                        const uint32_t hi = w >> 16;
                        const uint32_t olo =
                            lut_r[lo & 31] | lut_g[(lo >> 5) & 31] | lut_b[(lo >> 10) & 31];
                        const uint32_t ohi =
                            lut_r[hi & 31] | lut_g[(hi >> 5) & 31] | lut_b[(hi >> 10) & 31];
                        return olo | (ohi << 16);
                    };
                    for (int i = 0; i < 16; i += 4) {
                        dst[i] = blend_pair(dst[i]);
                        dst[i + 1] = blend_pair(dst[i + 1]);
                    }
                }
                for (; x <= x1; ++x) {
                    const uint32_t fhalf =
                        (f_hbase + ((x >> 6) << 12) + f_hoff[x & 63]) & 0x1fffffu;
                    const uint32_t d = vram16[fhalf];
                    vram16[fhalf] = static_cast<uint16_t>(lut_r[d & 31] | lut_g[(d >> 5) & 31] |
                                                          lut_b[(d >> 10) & 31]);
                }
            }
        } else {
            alignas(16) __m128i base_res[32];
            for (int i = 0; i < 32; ++i) {
                const float d8 = static_cast<float>(expand5(static_cast<uint32_t>(i)));
                const __m128 dst_f = _mm_set1_ps(d8);
                const __m128 delta = ab_b1 ? _mm_sub_ps(color, dst_f) : color;
                base_res[i] = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(delta, weight), dst_f));
            }
            bool row_ready[4] = {};
            uint16_t lut_r[4][4][32], lut_g[4][4][32], lut_b[4][4][32];
            for (int y = y0; y <= y1; ++y) {
                const int dy = y & 3;
                if (!row_ready[dy]) {
                    const int *dr = T.dither_matrix[dy];
                    for (int dx = 0; dx < 4; ++dx) {
                        const __m128i dv = _mm_set1_epi32(dr[dx]);
                        for (int i = 0; i < 32; ++i) {
                            auto result = _mm_add_epi32(base_res[i], dv);
                            if (!colclamp)
                                result = _mm_and_si128(result, _mm_set1_epi32(255));
                            const auto halves = _mm_packs_epi32(result, result);
                            const uint32_t rgba =
                                _mm_cvtsi128_si32(_mm_packus_epi16(halves, halves));
                            lut_r[dy][dx][i] = static_cast<uint16_t>(((rgba >> 3) & 0x1Fu) | a_bit);
                            lut_g[dy][dx][i] = static_cast<uint16_t>((rgba >> 6) & 0x3E0u);
                            lut_b[dy][dx][i] = static_cast<uint16_t>((rgba >> 9) & 0x7C00u);
                        }
                    }
                    row_ready[dy] = true;
                }
                const PixelRow frow(PSMCT16, T.fbp, T.fbw, y);
                const uint32_t f_hbase = frow.half_base;
                const uint16_t *DFS_RESTRICT const f_hoff = frow.half_offsets;
                for (int x = x0; x <= x1; ++x) {
                    const int dx = x & 3;
                    const uint32_t fhalf =
                        (f_hbase + ((x >> 6) << 12) + f_hoff[x & 63]) & 0x1fffffu;
                    const uint32_t d = vram16[fhalf];
                    vram16[fhalf] =
                        static_cast<uint16_t>(lut_r[dy][dx][d & 31] | lut_g[dy][dx][(d >> 5) & 31] |
                                              lut_b[dy][dx][(d >> 10) & 31]);
                }
            }
        }
        return;
    }
    const auto modulation = _mm_mul_ps(color, _mm_set1_ps(1.f / 128));
    uint32_t expanded[256];
    const uint32_t *palette =
        cached && indexed && !lifted_fast ? sprite_palette(tex, expanded) : nullptr;
    FilterAxis taps[kGsCoordSpan];
    if (tme) {
        for (int x = x0; x <= x1; ++x) {
            const float s = a.s + (b.s - a.s) * ((x + 0.5f - a.x) / dx);
            columns[x] = b.uv ? s : s * iq * T.tex.levels[0].w;
            if (!std::isfinite(columns[x]))
                cached = false;
            if (cached) {
                taps[x] = filter_axis(columns[x], linear, [&](int u) {
                    u = wrap1(u, tex.wms, level.w, level.minu, level.maxu);
                    if (lifted_fast)
                        return static_cast<uint32_t>(u);
                    return texture_offset(gs_locate(tex.psm, 0, 0, u, 0));
                });
            }
        }
    }
    for (int y = y0; y <= y1; ++y) {
        const Scanline line(T, y);
        if (!tme && simple) {
            for (int x = x0; x <= x1; ++x)
                write_color(T, line, x, y, z, color);
            continue;
        }
        const float t = tme ? a.t + (b.t - a.t) * ((y + 0.5f - a.y) / dy) : 0;
        const float v = tme && !b.uv ? t * iq * level.h : t;
        if (!cached || !std::isfinite(v)) {
            for (int x = x0; x <= x1; ++x)
                put_pixel(T, line, x, y, z, b.r, b.g, b.b, b.a, b.f, tme ? columns[x] : 0, v, lod);
            continue;
        }
        const auto row = filter_axis(v, linear, [&](int ytex) {
            ytex = wrap1(ytex, tex.wmt, level.h, level.minv, level.maxv);
            if (lifted_fast)
                return static_cast<uint32_t>(ytex) * static_cast<uint32_t>(level.w);
            return texture_offset(gs_locate(tex.psm, level.tbp, level.tbw, 0, ytex));
        });
        const auto read = [&](uint32_t col, uint32_t base) {
            if (lifted_fast)
                return level.lift[col + base];
            // Indexed column swaps toggle word bit 3, the only shared bit.
            if (tex.psm == PSMT8)
                return index8(palette, col, base);
            if (tex.psm == PSMT4) {
                const uint32_t n = ((col + (base & ~64u)) ^ (base & 64u)) & 0x7fffff;
                const auto byte = reinterpret_cast<const uint8_t *>(gs_vram)[n >> 1];
                return palette[(byte >> ((n & 1) * 4)) & 15];
            }
            const uint32_t n = (col + base) & 0x7fffff;
            const uint32_t word = gs_vram[n >> 3];
            return tex.psm == PSMCT32 ? word : texture_color(tex, (word >> ((n & 4) * 4)) & 65535);
        };
        g_texture_samples += (linear ? 4 : 1) * (x1 - x0 + 1);
        if (simple && (lifted_fast || tex.psm == PSMT8) && T.fpsm == PSMCT16 && abe && !T.ate &&
            tex.tfx == 0 && tex.tcc && T.zmsk) {
            gs_pixels_drawn += x1 - x0 + 1;
            g_blended += x1 - x0 + 1;
            const auto blend_row = [&](auto fetch) {
                if (T.ab_b == 1) {
                    if (T.colclamp)
                        blend16_row<true, true>(T, line.frame, x0, x1, y, taps, row, modulation,
                                                fetch);
                    else
                        blend16_row<true, false>(T, line.frame, x0, x1, y, taps, row, modulation,
                                                 fetch);
                } else if (T.colclamp) {
                    blend16_row<false, true>(T, line.frame, x0, x1, y, taps, row, modulation,
                                             fetch);
                } else {
                    blend16_row<false, false>(T, line.frame, x0, x1, y, taps, row, modulation,
                                              fetch);
                }
            };
            if (lifted_fast)
                blend_row([&](uint32_t col, uint32_t base) { return level.lift[col + base]; });
            else
                blend_row([&](uint32_t col, uint32_t base) { return index8(palette, col, base); });
            continue;
        }
        for (int x = x0; x <= x1; ++x) {
            if (simple) {
                auto source = filtered(taps[x], row, read);
                if (tex.tfx == 0)
                    source = _mm_min_ps(_mm_mul_ps(source, modulation), _mm_set1_ps(255));
                if (!tex.tcc)
                    source = _mm_blend_ps(source, color, 8);
                write_color(T, line, x, y, z, source);
                continue;
            }
            shade(T, line, x, y, z, b.r, b.g, b.b, b.a, b.f,
                  [&](float &r, float &g, float &blue, float &alpha) {
                      float rgba[4];
                      _mm_storeu_ps(rgba, filtered(taps[x], row, read));
                      r = rgba[0];
                      g = rgba[1];
                      blue = rgba[2];
                      alpha = rgba[3];
                  });
        }
    }
}
} // namespace dfs::gs_draw
