// SPDX-License-Identifier: GPL-3.0-or-later
// The drawing backend of the GS, stage B. A software rasteriser behind the register file of gs.cpp.
// It draws into the local memory itself, through the page, block and column layout, so that image
// moves, the display read and the read back of the program see what it drew. Points, lines, strips,
// triangles, fans and sprites, with gouraud shading, perspective correct texture, the CLUT formats,
// alpha test, depth test, alpha blending, fog, scissor and the frame mask.
#include "gs/gs_state.h"
#include "renderer/r_native.h"
#include "renderer/r_public.h"
#include "shim.h"
#include "sys/sys_frame.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

uint64_t gs_pixels_drawn;
bool gs_lift_enabled = true;
uint64_t gs_lift_lifts, gs_lift_hits;
static uint64_t g_texture_samples, g_kinds[8], g_blended, g_atest_fail, g_ztest_fail;

namespace {
struct Vtx {
    float x, y; // in pixels, offset removed
    uint32_t z;
    float r, g, b, a;
    float s, t, q; // ST and Q, or U and V in texels with q = 1
    float f;
    bool uv;
};
Vtx g_q[3];
int g_n = 0;
uint32_t g_clut[2][256]; // per context, as RGBA8888 with R in the low byte, A in the high byte
alignas(16) __m128 g_clut_f[2][256];
bool g_clut_alpha128[2];
bool g_clut_valid[2];
uint64_t g_clut_key[2];
uint64_t g_clut_gen[2];
uint64_t g_clut_hash[2]; // of the loaded entries, part of the key of a lifted indexed texture
uint32_t g_clut_cbp[2];
// Last XYOFFSET vertical half-pixel parity rendered into each 512-page framebuffer slot (-1 =
// unknown).
int8_t g_fbp_field[512];
bool g_fbp_field_init = false;

inline uint64_t REG(int r) {
    return gs_reg[r];
}

struct Ctx {
    uint64_t prim, tex0, tex1, clamp, xyoffset, scissor, alpha, test, frame, zbuf, fba;
    int c;
};
inline void record_fbp_field(const Ctx &c) {
    if (!g_fbp_field_init) {
        std::memset(g_fbp_field, -1, sizeof g_fbp_field);
        g_fbp_field_init = true;
    }
    const uint32_t fbp_page = static_cast<uint32_t>(c.frame & 0x1FFu);
    const int ofy_frac = static_cast<int>((c.xyoffset >> 32) & 0xFu);
    g_fbp_field[fbp_page] = (ofy_frac >= 8) ? 1 : 0;
}
inline Ctx context_of(int ctx) {
    Ctx x;
    x.prim = REG(R_PRIM);
    x.c = ctx;
    x.tex0 = REG(x.c ? R_TEX0_2 : R_TEX0_1);
    x.tex1 = REG(x.c ? R_TEX1_2 : R_TEX1_1);
    x.clamp = REG(x.c ? R_CLAMP_2 : R_CLAMP_1);
    x.xyoffset = REG(x.c ? R_XYOFFSET_2 : R_XYOFFSET_1);
    x.scissor = REG(x.c ? R_SCISSOR_2 : R_SCISSOR_1);
    x.alpha = REG(x.c ? R_ALPHA_2 : R_ALPHA_1);
    x.test = REG(x.c ? R_TEST_2 : R_TEST_1);
    x.frame = REG(x.c ? R_FRAME_2 : R_FRAME_1);
    x.zbuf = REG(x.c ? R_ZBUF_2 : R_ZBUF_1);
    x.fba = REG(x.c ? R_FBA_2 : R_FBA_1);
    return x;
}
inline Ctx context() {
    return context_of(static_cast<int>((REG(R_PRIM) >> 9) & 1));
}

inline uint32_t expand5(uint32_t v) {
    return (v << 3) | (v >> 2);
}
// A pixel of a memory format as RGBA, R in the low byte
inline uint32_t to_rgba(int psm, uint32_t v) {
    switch (psm) {
    case PSMCT32:
        return v;
    case PSMCT24:
        return (v & 0xFFFFFF) | 0x80000000u;
    case PSMCT16:
    case PSMCT16S:
        return expand5(v & 31) | expand5((v >> 5) & 31) << 8 | expand5((v >> 10) & 31) << 16 |
               ((v >> 15) & 1 ? 0x80000000u : 0);
    }
    return v;
}
inline uint32_t from_rgba(int psm, uint32_t c) {
    switch (psm) {
    case PSMCT32:
        return c;
    case PSMCT24:
        return c & 0xFFFFFF;
    case PSMCT16:
    case PSMCT16S:
        return ((c & 0xFF) >> 3) | (((c >> 8) & 0xFF) >> 3) << 5 | (((c >> 16) & 0xFF) >> 3) << 10 |
               ((c >> 31) & 1) << 15;
    }
    return c;
}

inline __m128 channels(uint32_t rgba) {
    return _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(rgba)));
}

// ---- the CLUT ----
void load_clut(int c, uint64_t tex0) {
    int psm = (tex0 >> 20) & 63;
    const int bits = gs_psm_bits(psm);
    if (bits > 8)
        return;
    const uint32_t cbp = (tex0 >> 37) & 0x3FFF;
    const int cpsm = (tex0 >> 51) & 15;
    const bool csm2 = (tex0 >> 55) & 1;
    const int csa = (tex0 >> 56) & 15;
    const int n = 1 << bits;
    const bool clut16 = cpsm == PSMCT16 || cpsm == PSMCT16S;
    const int cp = clut16 || cpsm == PSMCT24 ? cpsm : PSMCT32;
    const uint64_t texclut = csm2 ? (REG(R_TEXCLUT) & 0x3FFFFFull) : 0ull;
    const uint64_t key = static_cast<uint64_t>(bits) | (static_cast<uint64_t>(cbp) << 8) |
                         (static_cast<uint64_t>(cpsm) << 24) | (static_cast<uint64_t>(csm2) << 28) |
                         (static_cast<uint64_t>(csa) << 29) | (texclut << 33);
    if (g_clut_valid[c] && g_clut_gen[c] == gs_vram_gen && g_clut_key[c] == key)
        return;
    static constexpr auto csm1_32_off = [] {
        std::array<uint16_t, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const int j = (i & 0xE7) | ((i & 0x10) >> 1) | ((i & 8) << 1);
            table[i] = static_cast<uint16_t>(gs_locate(PSMCT32, 0, 1, j & 15, j >> 4).word);
        }
        return table;
    }();
    uint32_t alpha_diff = 0;
    if (!csm2 && n == 256 && cp == PSMCT32 && csa == 0) {
        const uint32_t base = cbp << 6;
        for (int i = 0; i < 256; ++i) {
            const uint32_t rgba = gs_vram[(base + csm1_32_off[i]) & 0xFFFFFu];
            g_clut[c][i] = rgba;
            g_clut_f[c][i] = channels(rgba);
            alpha_diff |= (rgba & 0xFF000000u) ^ 0x80000000u;
        }
    } else if (!csm2 && n == 16 && cp == PSMCT32) {
        static constexpr auto csm1_4_off = [] {
            std::array<uint16_t, 16> table{};
            for (int i = 0; i < 16; ++i) {
                const int x = i & 7;
                const int y = (i & 8) >> 3;
                table[i] = static_cast<uint16_t>(gs_locate(PSMCT32, 0, 1, x, y).word);
            }
            return table;
        }();
        const uint32_t base = cbp << 6;
        for (int i = 0; i < 16; ++i) {
            const uint32_t rgba = gs_vram[(base + csm1_4_off[i]) & 0xFFFFFu];
            g_clut[c][i] = rgba;
            g_clut_f[c][i] = channels(rgba);
            alpha_diff |= (rgba & 0xFF000000u) ^ 0x80000000u;
        }
    } else {
        const int cbw = texclut & 63, cou = ((texclut >> 6) & 63) * 16,
                  cov = (texclut >> 12) & 1023;
        for (int i = 0; i < n; ++i) {
            uint32_t v;
            if (csm2) {
                v = gs_px_read(cp, cbp, cbw, cou + i, cov);
            } else if (n == 16 || clut16) {
                const int x = (i & 7) + ((i & 16) >> 1);
                const int y = ((i & 8) >> 3) + ((i >> 5) * 2);
                v = gs_px_read(cp, cbp, 1, x, y);
            } else {
                const int entry = std::min((i >> 4) + csa, 15) * 16 + (i & 15);
                const int j = (entry & 0xE7) | ((entry & 0x10) >> 1) | ((entry & 8) << 1);
                v = gs_px_read(cp, cbp, 1, j & 15, j >> 4);
            }
            const uint32_t rgba = to_rgba(cp, v);
            g_clut[c][i] = rgba;
            g_clut_f[c][i] = channels(rgba);
            alpha_diff |= (rgba & 0xFF000000u) ^ 0x80000000u;
        }
    }
    g_clut_alpha128[c] = (alpha_diff == 0u);
    uint64_t hash = 1469598103934665603ull;
    for (int i = 0; i < n; ++i)
        hash = (hash ^ g_clut[c][i]) * 1099511628211ull;
    g_clut_hash[c] = hash;
    g_clut_key[c] = key;
    g_clut_gen[c] = gs_vram_gen;
    g_clut_cbp[c] = cbp;
    g_clut_valid[c] = true;
}

// ---- texture fetch ----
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
inline uint32_t texel(const Tex &t, const TexLevel &level, int u, int v) {
    u = wrap1(u, t.wms, level.w, level.minu, level.maxu);
    v = wrap1(v, t.wmt, level.h, level.minv, level.maxv);
    ++g_texture_samples;
    if (level.lift && static_cast<unsigned>(u) < static_cast<unsigned>(level.w) &&
        static_cast<unsigned>(v) < static_cast<unsigned>(level.h))
        return level.lift[static_cast<size_t>(v) * level.w + u];
    return texture_color(t, gs_px_read(t.psm, level.tbp, level.tbw, u, v));
}

#if defined(__GNUC__) || defined(__clang__)
#define DFS_FORCE_INLINE __attribute__((always_inline)) inline
#define DFS_RESTRICT __restrict__
#elif defined(_MSC_VER)
#define DFS_FORCE_INLINE __forceinline
#define DFS_RESTRICT __restrict
#else
#define DFS_FORCE_INLINE inline
#define DFS_RESTRICT
#endif

inline int fast_floor(float v) {
    return _mm_cvtss_si32(_mm_floor_ss(_mm_setzero_ps(), _mm_set_ss(v)));
}

DFS_FORCE_INLINE __m128 bilinear_f(__m128 p00, __m128 p10, __m128 p01, __m128 p11, float fu,
                                   float fv) {
    const __m128 vfu = _mm_set1_ps(fu);
    const __m128 top = _mm_add_ps(p00, _mm_mul_ps(_mm_sub_ps(p10, p00), vfu));
    const __m128 bot = _mm_add_ps(p01, _mm_mul_ps(_mm_sub_ps(p11, p01), vfu));
    return _mm_add_ps(top, _mm_mul_ps(_mm_sub_ps(bot, top), _mm_set1_ps(fv)));
}

inline __m128 bilinear(uint32_t c00, uint32_t c10, uint32_t c01, uint32_t c11, float fu, float fv) {
    return bilinear_f(channels(c00), channels(c10), channels(c01), channels(c11), fu, fv);
}

inline __m128 linear2_f(__m128 first, __m128 second, float fraction) {
    return _mm_add_ps(_mm_mul_ps(first, _mm_set1_ps(1.0f - fraction)),
                      _mm_mul_ps(second, _mm_set1_ps(fraction)));
}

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

inline uint32_t index8(const uint32_t *palette, uint32_t col, uint32_t row) {
    const uint32_t byte = ((col + (row & ~32u)) ^ (row & 32u)) & 0x3fffff;
    return palette[reinterpret_cast<const uint8_t *>(gs_vram)[byte]];
}

inline __m128 index8_f(const __m128 *palette_f, uint32_t col, uint32_t row) {
    const uint32_t byte = ((col + (row & ~32u)) ^ (row & 32u)) & 0x3fffff;
    return palette_f[reinterpret_cast<const uint8_t *>(gs_vram)[byte]];
}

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

inline float texture_lod(const Tex &t, float q, bool uv) {
    if (t.single_filter || uv || t.fixed_lod || !std::isfinite(q))
        return t.lod_bias;
    if (q == 0)
        return std::numeric_limits<float>::infinity();
    return t.lod_bias - t.lod_scale * fast_log2_abs(q);
}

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

// ---- the pixel pipeline ----
struct Target {
    int fpsm, zpsm;
    uint32_t fbp, fbw, zbp;
    uint32_t fbmask;
    bool zmsk;
    int sx0, sx1, sy0, sy1;
    bool ate, zte;
    int atst, aref, afail, ztst;
    bool date, datm;
    bool abe, pabe, fge, tme, colclamp;
    int ab_a, ab_b, ab_c, ab_d, fix;
    uint32_t fogcol;
    bool fba, dither;
    int dither_matrix[4][4];
    uint32_t alpha_mask, zmax;
    Tex tex;
};

inline bool atest(int mode, int a, int ref) {
    switch (mode) {
    case 0:
        return false;
    case 1:
        return true;
    case 2:
        return a < ref;
    case 3:
        return a <= ref;
    case 4:
        return a == ref;
    case 5:
        return a >= ref;
    case 6:
        return a > ref;
    default:
        return a != ref;
    }
}

// Frame and depth bases are page aligned. Within a page the row and
// column select disjoint bits, and depth toggles block bits 3 and 4
// independently across the row and column tables.
struct PixelRow {
    static constexpr auto columns(int format, uint32_t xor_mask = 0) {
        std::array<uint16_t, 64> words{};
        for (int x = 0; x < 64; ++x)
            words[x] = static_cast<uint16_t>(gs_locate(format, 0, 0, x, 0).word ^ xor_mask);
        return words;
    }
    static constexpr auto half_columns(const std::array<uint16_t, 64> &words) {
        std::array<uint16_t, 64> halves{};
        for (int x = 0; x < 64; ++x)
            halves[x] = static_cast<uint16_t>((words[x] << 1) | ((x >> 3) & 1));
        return halves;
    }
    static constexpr auto rows32(int format, uint32_t xor_mask = 0) {
        std::array<uint16_t, 32> words{};
        for (int y = 0; y < 32; ++y)
            words[y] = static_cast<uint16_t>(gs_locate(format, 0, 1, 0, y).word ^ xor_mask);
        return words;
    }
    static constexpr auto rows64(int format, uint32_t xor_mask = 0) {
        std::array<uint16_t, 64> words{};
        for (int y = 0; y < 64; ++y)
            words[y] = static_cast<uint16_t>(gs_locate(format, 0, 1, 0, y).word ^ xor_mask);
        return words;
    }

    int format = 0, y = 0;
    uint32_t bp = 0, bw = 0, base = 0, half_base = 0, mask = 0;
    const uint16_t *offsets = nullptr;
    const uint16_t *half_offsets = nullptr;

    PixelRow() = default;

    PixelRow(int psm, uint32_t page, uint32_t width, int line)
        : format(psm), y(line), bp(page), bw(width) {
        static constexpr auto wide = columns(PSMCT32);
        static constexpr auto narrow = columns(PSMCT16);
        static constexpr auto swapped = columns(PSMCT16S);
        static constexpr auto z32_cols = columns(PSMCT32, 16u << 6);
        static constexpr auto z16_cols = columns(PSMCT16, 8u << 6);
        static constexpr auto z16s_cols = columns(PSMCT16S, 16u << 6);
        static constexpr auto h_narrow = half_columns(narrow);
        static constexpr auto h_swapped = half_columns(swapped);
        static constexpr auto h_z16 = half_columns(z16_cols);
        static constexpr auto h_z16s = half_columns(z16s_cols);
        static constexpr auto r32 = rows32(PSMCT32);
        static constexpr auto rz32 = rows32(PSMCT32, 8u << 6);
        static constexpr auto r16 = rows64(PSMCT16);
        static constexpr auto r16s = rows64(PSMCT16S);
        static constexpr auto rz16 = rows64(PSMCT16, 16u << 6);
        static constexpr auto rz16s = rows64(PSMCT16S, 8u << 6);
        if (bp & 31u)
            return;
        switch (psm) {
        case PSMCT32:
            offsets = wide.data();
            base = ((bp << 6) + (((y >> 5) * bw) << 11) + r32[y & 31]) & 0xFFFFFu;
            mask = 0xFFFFFFFFu;
            break;
        case PSMCT24:
            offsets = wide.data();
            base = ((bp << 6) + (((y >> 5) * bw) << 11) + r32[y & 31]) & 0xFFFFFu;
            mask = 0xFFFFFFu;
            break;
        case PSMZ32:
            offsets = z32_cols.data();
            base = ((bp << 6) + (((y >> 5) * bw) << 11) + rz32[y & 31]) & 0xFFFFFu;
            mask = 0xFFFFFFFFu;
            break;
        case PSMZ24:
            offsets = z32_cols.data();
            base = ((bp << 6) + (((y >> 5) * bw) << 11) + rz32[y & 31]) & 0xFFFFFu;
            mask = 0xFFFFFFu;
            break;
        case PSMCT16:
            offsets = narrow.data();
            half_offsets = h_narrow.data();
            base = ((bp << 6) + (((y >> 6) * bw) << 11) + r16[y & 63]) & 0xFFFFFu;
            half_base = base << 1;
            mask = 0xFFFFu;
            break;
        case PSMCT16S:
            offsets = swapped.data();
            half_offsets = h_swapped.data();
            base = ((bp << 6) + (((y >> 6) * bw) << 11) + r16s[y & 63]) & 0xFFFFFu;
            half_base = base << 1;
            mask = 0xFFFFu;
            break;
        case PSMZ16:
            offsets = z16_cols.data();
            half_offsets = h_z16.data();
            base = ((bp << 6) + (((y >> 6) * bw) << 11) + rz16[y & 63]) & 0xFFFFFu;
            half_base = base << 1;
            mask = 0xFFFFu;
            break;
        case PSMZ16S:
            offsets = z16s_cols.data();
            half_offsets = h_z16s.data();
            base = ((bp << 6) + (((y >> 6) * bw) << 11) + rz16s[y & 63]) & 0xFFFFFu;
            half_base = base << 1;
            mask = 0xFFFFu;
            break;
        default:
            return;
        }
    }

    uint32_t word_at(int x) const {
        return (base + ((x >> 6) << 11) + offsets[x & 63]) & 0xfffff;
    }

    uint32_t half_at(int x) const {
        return (half_base + ((x >> 6) << 12) + half_offsets[x & 63]) & 0x1fffff;
    }

    GsPixelLocation at(int x) const {
        if (!offsets)
            return gs_locate(format, bp, bw, x, y);
        return {word_at(x), mask, mask == 0xffff ? (x & 8) * 2 : 0};
    }

    GsPixelLocation at16(int x) const {
        return {word_at(x), 0xffff, (x & 8) * 2};
    }

    GsPixelLocation at_z16(int x) const {
        return {word_at(x), 0xffff, (x & 8) * 2};
    }
};

struct Scanline {
    PixelRow frame, depth;
    Scanline(const Target &t, int y, bool need_depth = true)
        : frame(t.fpsm, t.fbp, t.fbw, y),
          depth(need_depth ? PixelRow(t.zpsm, t.zbp, t.fbw, y) : PixelRow()) {}
};

static_assert(std::endian::native == std::endian::little,
              "gs_draw 16-bit halfword VRAM access requires little-endian");

inline uint16_t *vram16_ptr() {
    return reinterpret_cast<uint16_t *>(gs_vram);
}

inline uint32_t pack_rgba16(uint32_t rgba) {
    return ((rgba >> 3) & 0x1Fu) | ((rgba >> 6) & 0x3E0u) | ((rgba >> 9) & 0x7C00u) |
           ((rgba >> 16) & 0x8000u);
}

inline void store_pixel(GsPixelLocation loc, uint32_t value) {
    auto &word = gs_vram[loc.word];
    word = (word & ~(loc.mask << loc.shift)) | ((value & loc.mask) << loc.shift);
}

template <class Fetch>
inline void shade(const Target &T, const Scanline &line, int x, int y, uint32_t z, float r, float g,
                  float b, float a, float f, Fetch fetch) {
    z = std::min(z, T.zmax);
    const bool test_depth = T.zte && T.ztst != 1;
    GsPixelLocation depth{};
    if (test_depth || !T.zmsk)
        depth = line.depth.at(x);
    auto rejected = [&] {
        const uint32_t old = (gs_vram[depth.word] >> depth.shift) & depth.mask;
        if (T.ztst && (z > old || (T.ztst == 2 && z == old)))
            return false;
        ++g_ztest_fail;
        return true;
    };
    // Keep the order of failure counters when either alpha test can reject.
    const bool early = !T.date && (!T.ate || T.atst == 1);
    if (test_depth && early && rejected())
        return;
    // texture
    float tr = r, tg = g, tb = b, ta = a;
    if (T.tme) {
        float cr, cg, cb, ca;
        fetch(cr, cg, cb, ca);
        if (!T.tex.tcc)
            ca = a;
        switch (T.tex.tfx) {
        case 0:
            tr = cr * r / 128.0f;
            tg = cg * g / 128.0f;
            tb = cb * b / 128.0f;
            ta = T.tex.tcc ? ca * a / 128.0f : a;
            break;
        case 1:
            tr = cr;
            tg = cg;
            tb = cb;
            ta = T.tex.tcc ? ca : a;
            break;
        case 2:
            tr = cr * r / 128.0f + a;
            tg = cg * g / 128.0f + a;
            tb = cb * b / 128.0f + a;
            ta = T.tex.tcc ? ca + a : a;
            break;
        default:
            tr = cr * r / 128.0f + a;
            tg = cg * g / 128.0f + a;
            tb = cb * b / 128.0f + a;
            ta = T.tex.tcc ? ca : a;
            break;
        }
        auto cl = [](float v) { return v < 0 ? 0.0f : (v > 255 ? 255.0f : v); };
        tr = cl(tr);
        tg = cl(tg);
        tb = cl(tb);
        ta = cl(ta);
    }
    if (T.fge) {
        float ff = f / 255.0f;
        tr = ff * tr + (1 - ff) * (T.fogcol & 255);
        tg = ff * tg + (1 - ff) * ((T.fogcol >> 8) & 255);
        tb = ff * tb + (1 - ff) * ((T.fogcol >> 16) & 255);
    }
    int ia = (int)ta;
    // alpha test
    const uint32_t alpha = static_cast<uint32_t>(ia) & 255;
    const bool blend = T.abe && (!T.pabe || (alpha & 128));
    bool fb_write = true, z_write = true, rgb_only = false;
    if (T.ate) {
        if (!atest(T.atst, alpha, T.aref)) {
            ++g_atest_fail;
            switch (T.afail) {
            case 0:
                return;
            case 1:
                z_write = false;
                break;
            case 2:
                fb_write = false;
                break;
            default:
                rgb_only = true;
                z_write = false;
                break;
            }
        }
    }
    // destination alpha test
    const bool read_dst =
        T.date ||
        (fb_write && (T.fbmask || rgb_only ||
                      (blend && (T.ab_a == 1 || T.ab_b == 1 || T.ab_c == 1 || T.ab_d == 1))));
    const auto location = line.frame.at(x);
    uint32_t &word = gs_vram[location.word];
    uint32_t dpx = read_dst ? (word >> location.shift) & location.mask : 0;
    uint32_t dst = read_dst ? to_rgba(T.fpsm, dpx) : 0;
    if (T.date) {
        int da = T.fpsm == PSMCT32 ? (dst >> 31)
                                   : (T.fpsm == PSMCT16 || T.fpsm == PSMCT16S ? (dst >> 31) : 1);
        if (da != (int)T.datm)
            return;
    }
    if (test_depth && !early && rejected())
        return;
    // Source-only blend. No destination channels participate in this equation.
    if (blend && fb_write && T.ab_a == 0 && T.ab_b == 2 && T.ab_c == 0 && T.ab_d == 2) {
        const float weight = alpha / 128.0f;
        tr *= weight;
        tg *= weight;
        tb *= weight;
        ++g_blended;
    } else if (blend && fb_write) {
        float sc[3] = {tr, tg, tb},
              dc[3] = {(float)(dst & 255), (float)((dst >> 8) & 255), (float)((dst >> 16) & 255)};
        float asrc = (float)(ia & 255), adst = T.fpsm == PSMCT32 ? (float)(dst >> 24) : 128.0f;
        float cf = T.ab_c == 0 ? asrc : (T.ab_c == 1 ? adst : (float)T.fix);
        float out[3];
        for (int k = 0; k < 3; ++k) {
            float A = T.ab_a == 0 ? sc[k] : (T.ab_a == 1 ? dc[k] : 0),
                  B = T.ab_b == 0 ? sc[k] : (T.ab_b == 1 ? dc[k] : 0),
                  D = T.ab_d == 0 ? sc[k] : (T.ab_d == 1 ? dc[k] : 0);
            out[k] = (A - B) * cf / 128.0f + D;
        }
        tr = out[0];
        tg = out[1];
        tb = out[2];
        ++g_blended;
    }
    if (fb_write) {
        const int d = T.dither ? T.dither_matrix[y & 3][x & 3] : 0;
        auto channel = [&](float value) -> uint32_t {
            int component = static_cast<int>(value) + d;
            return T.colclamp ? std::clamp(component, 0, 255) : (component & 255);
        };
        uint32_t src = channel(tr) | channel(tg) << 8 | channel(tb) << 16 | alpha << 24;
        if (T.fba)
            src |= 0x80000000u;
        uint32_t px = from_rgba(T.fpsm, src);
        const uint32_t mask = T.fbmask | (rgb_only ? T.alpha_mask : 0);
        px = (px & ~mask) | (dpx & mask);
        word =
            (word & ~(location.mask << location.shift)) | ((px & location.mask) << location.shift);
        ++gs_pixels_drawn;
    }
    if (z_write && !T.zmsk)
        store_pixel(depth, z);
}

inline void put_pixel(const Target &T, const Scanline &line, int x, int y, uint32_t z, float r,
                      float g, float b, float a, float f, float u, float v, float lod) {
    shade(T, line, x, y, z, r, g, b, a, f, [&](float &cr, float &cg, float &cb, float &ca) {
        sample(T.tex, u, v, lod, cr, cg, cb, ca);
    });
}

inline bool in_scissor(const Target &T, int x, int y) {
    return x >= T.sx0 && x <= T.sx1 && y >= T.sy0 && y <= T.sy1;
}

inline float inverse_q(float q) {
    return q != 0 ? 1.0f / q : 0;
}

inline void put_vertex_pixel(const Target &T, const Scanline &line, int x, int y, uint32_t z,
                             float r, float g, float b, float a, float f, float s, float t, float q,
                             bool uv) {
    // Reject hidden pixels before the perspective divide and LOD calculation.
    shade(T, line, x, y, z, r, g, b, a, f, [&](float &cr, float &cg, float &cb, float &ca) {
        if (!uv) {
            const float iq = inverse_q(q);
            s = s * iq * T.tex.levels[0].w;
            t = t * iq * T.tex.levels[0].h;
        }
        sample(T.tex, s, t, texture_lod(T.tex, q, uv), cr, cg, cb, ca);
    });
}

// ---- the texel lift ----
// A texture level and its CLUT, decoded once from the swizzled pages by the guest decoder itself
// (texture_color over gs_px_read), so a lifted texel is the texel the guest path returns. The key
// holds everything the decode reads besides the pages: format, base, width, size, the alpha rules
// and the CLUT entries. The pages are watched by their write stamps. An entry whose pages were
// written is lifted again, and register_texture gives the same handle when the content is equal.
// The cache has no fixed count: one entry per descriptor ever seen.
struct LiftEntry {
    dfs::renderer::TextureHandle handle;
    uint64_t epoch, stamp, checked;
};
std::map<std::array<uint64_t, 3>, LiftEntry> g_lift;
GsPageSpan g_dirty[2]; // the pages the draw in flight writes, never lifted from
int g_dirty_n;

inline bool spans_overlap(const GsPageSpan &a, const GsPageSpan &b) {
    if (!a.count || !b.count)
        return false;
    return ((b.first - a.first) & (kGsPages - 1)) < a.count ||
           ((a.first - b.first) & (kGsPages - 1)) < b.count;
}

dfs::renderer::TextureHandle lift_level(const Tex &t, const TexLevel &l, const uint32_t *&texels) {
    namespace renderer = dfs::renderer;
    texels = nullptr;
    if (!gs_lift_enabled || l.w > 1024 || l.h > 1024)
        return renderer::kNoTexture;
    const GsPageSpan span = gs_rect_pages(t.psm, l.tbp, l.tbw, 0, 0, l.w, l.h);
    for (int i = 0; i < g_dirty_n; ++i)
        if (spans_overlap(span, g_dirty[i]))
            return renderer::kNoTexture;
    const std::array<uint64_t, 3> key = {
        static_cast<uint64_t>(t.psm) | static_cast<uint64_t>(t.cps) << 8 |
            static_cast<uint64_t>(t.aem) << 12 | static_cast<uint64_t>(t.ta0) << 16 |
            static_cast<uint64_t>(t.ta1) << 24 | static_cast<uint64_t>(l.tbp) << 32 |
            static_cast<uint64_t>(l.tbw) << 48,
        static_cast<uint64_t>(l.w) | static_cast<uint64_t>(l.h) << 16, t.palette_hash};
    const uint64_t epoch = renderer::registry_epoch();
    const auto found = g_lift.find(key);
    if (found != g_lift.end() && found->second.epoch == epoch) {
        LiftEntry &e = found->second;
        if (e.checked == gs_write_clock || gs_span_stamp(span) == e.stamp) {
            if (const renderer::Texture *tx = renderer::texture(e.handle)) {
                e.checked = gs_write_clock;
                ++gs_lift_hits;
                texels = tx->texels.data();
                return e.handle;
            }
        }
    }
    std::vector<uint32_t> px(static_cast<size_t>(l.w) * static_cast<size_t>(l.h));
    for (int y = 0; y < l.h; ++y)
        for (int x = 0; x < l.w; ++x)
            px[static_cast<size_t>(y) * l.w + x] =
                texture_color(t, gs_px_read(t.psm, l.tbp, l.tbw, x, y));
    const renderer::TextureHandle handle = renderer::register_texture(l.w, l.h, px);
    const renderer::Texture *tx = renderer::texture(handle);
    if (!tx)
        return renderer::kNoTexture;
    ++gs_lift_lifts;
    g_lift[key] = {handle, epoch, gs_span_stamp(span), gs_write_clock};
    texels = tx->texels.data();
    return handle;
}

// Points every level at its lift. One level that cannot lift leaves the whole texture on the guest
// path, so a draw never mixes the two across mip levels.
void lift_tex(Tex &t) {
    t.lifted = false;
    for (TexLevel &l : t.levels)
        l.lift = nullptr;
    if (!gs_lift_enabled)
        return;
    for (int i = 0; i <= t.max_level; ++i) {
        const uint32_t *texels = nullptr;
        if (lift_level(t, t.levels[i], texels) == dfs::renderer::kNoTexture) {
            for (TexLevel &l : t.levels)
                l.lift = nullptr;
            return;
        }
        t.levels[i].lift = texels;
    }
    for (int i = 0; i <= t.max_level; ++i)
        t.levels[i].fast_repeat = false;
    t.lifted = true;
}

// Stamps the pages a draw can write, the frame and depth buffers under the primitive and the
// scissor, before the draw runs. A texture on those pages is stale from here, and a draw never
// samples a lift of its own target.
void note_draw_writes(const Ctx &c) {
    g_dirty_n = 0;
    const int sx0 = static_cast<int>(c.scissor & 0x7FF),
              sx1 = static_cast<int>((c.scissor >> 16) & 0x7FF),
              sy0 = static_cast<int>((c.scissor >> 32) & 0x7FF),
              sy1 = static_cast<int>((c.scissor >> 48) & 0x7FF);
    float lo_x = 1e9f, hi_x = -1e9f, lo_y = 1e9f, hi_y = -1e9f;
    for (int i = 0; i < g_n; ++i) {
        const float x = std::clamp(g_q[i].x, -4096.0f, 4096.0f);
        const float y = std::clamp(g_q[i].y, -4096.0f, 4096.0f);
        lo_x = std::min(lo_x, x);
        hi_x = std::max(hi_x, x);
        lo_y = std::min(lo_y, y);
        hi_y = std::max(hi_y, y);
    }
    const int x0 = std::max(static_cast<int>(std::floor(lo_x)) - 1, sx0),
              x1 = std::min(static_cast<int>(std::ceil(hi_x)) + 1, sx1),
              y0 = std::max(static_cast<int>(std::floor(lo_y)) - 1, sy0),
              y1 = std::min(static_cast<int>(std::ceil(hi_y)) + 1, sy1);
    if (x1 < x0 || y1 < y0)
        return;
    int fpsm = static_cast<int>((c.frame >> 24) & 63);
    if (fpsm == 0x1B)
        fpsm = PSMCT32;
    const uint32_t fbw = std::max<uint32_t>(1, static_cast<uint32_t>((c.frame >> 16) & 63));
    g_dirty[g_dirty_n++] = gs_rect_pages(fpsm, static_cast<uint32_t>(c.frame & 0x1FF) * 32, fbw, x0,
                                         y0, x1 - x0 + 1, y1 - y0 + 1);
    if (!((c.zbuf >> 32) & 1))
        g_dirty[g_dirty_n++] = gs_rect_pages(static_cast<int>(((c.zbuf >> 24) & 15) | 0x30),
                                             static_cast<uint32_t>(c.zbuf & 0x1FF) * 32, fbw, x0,
                                             y0, x1 - x0 + 1, y1 - y0 + 1);
    for (int i = 0; i < g_dirty_n; ++i)
        gs_vram_stamp(g_dirty[i]);
}

void setup_tex(Tex &t, const Ctx &c);

Target make_target(const Ctx &c, bool tme, bool abe, bool fge) {
    Target T{};
    T.fpsm = (c.frame >> 24) & 63;
    if (T.fpsm == 0x1B)
        T.fpsm = PSMCT32;
    T.fbp = (uint32_t)(c.frame & 0x1FF) * 32;
    T.fbw = (uint32_t)((c.frame >> 16) & 63);
    if (!T.fbw)
        T.fbw = 1;
    for (int k = 0; k < 2; ++k) {
        if (g_clut_valid[k] && (((g_clut_cbp[k] - T.fbp) & 0x3FFFu) < 1024u))
            g_clut_valid[k] = false;
    }
    const bool frame16 = T.fpsm == PSMCT16 || T.fpsm == PSMCT16S;
    T.fbmask = from_rgba(T.fpsm, static_cast<uint32_t>(c.frame >> 32));
    T.alpha_mask = frame16 ? 0x8000 : 0xFF000000u;
    T.dither = frame16 && (REG(R_DTHE) & 1);
    if (T.dither) {
        uint64_t dimx = REG(R_DIMX);
        for (auto &row : T.dither_matrix)
            for (int &entry : row) {
                entry = static_cast<int>((dimx & 7) ^ 4) - 4;
                dimx >>= 4;
            }
    }
    T.zpsm = (int)(((c.zbuf >> 24) & 15) | 0x30);
    T.zbp = (uint32_t)(c.zbuf & 0x1FF) * 32;
    T.zmsk = (c.zbuf >> 32) & 1;
    T.zmax = T.zpsm == PSMZ16 || T.zpsm == PSMZ16S ? 0xFFFF
             : T.zpsm == PSMZ24                    ? 0xFFFFFF
                                                   : 0xFFFFFFFFu;
    T.sx0 = (int)(c.scissor & 0x7FF);
    T.sx1 = (int)((c.scissor >> 16) & 0x7FF);
    T.sy0 = (int)((c.scissor >> 32) & 0x7FF);
    T.sy1 = (int)((c.scissor >> 48) & 0x7FF);
    T.ate = c.test & 1;
    T.atst = (c.test >> 1) & 7;
    T.aref = (c.test >> 4) & 255;
    T.afail = (c.test >> 12) & 3;
    T.date = (c.test >> 14) & 1;
    T.datm = (c.test >> 15) & 1;
    T.zte = (c.test >> 16) & 1;
    T.ztst = (c.test >> 17) & 3;
    T.abe = abe;
    T.pabe = REG(R_PABE) & 1;
    T.fge = fge;
    T.tme = tme;
    T.colclamp = REG(R_COLCLAMP) & 1;
    T.ab_a = c.alpha & 3;
    T.ab_b = (c.alpha >> 2) & 3;
    T.ab_c = (c.alpha >> 4) & 3;
    T.ab_d = (c.alpha >> 6) & 3;
    T.fix = (int)((c.alpha >> 32) & 255);
    T.fogcol = (uint32_t)REG(R_FOGCOL) & 0xFFFFFF;
    T.fba = c.fba & 1;
    if (tme) {
        setup_tex(T.tex, c);
        lift_tex(T.tex);
    }
    return T;
}

void setup_tex(Tex &t, const Ctx &c) {
    {
        t.psm = (c.tex0 >> 20) & 63;
        t.palette = gs_psm_bits(t.psm) <= 8 ? g_clut[c.c] : nullptr;
        t.palette_hash = t.palette ? g_clut_hash[c.c] : 0;
        t.palette_f = t.palette ? g_clut_f[c.c] : nullptr;
        t.palette_alpha128 = t.palette ? g_clut_alpha128[c.c] : false;
        t.cps = t.palette ? (c.tex0 >> 51) & 15 : t.psm;
        t.tcc = (c.tex0 >> 34) & 1;
        t.tfx = (c.tex0 >> 35) & 3;
        t.wms = c.clamp & 3;
        t.wmt = (c.clamp >> 2) & 3;
        t.mag_linear = (c.tex1 >> 5) & 1;
        t.min_filter = (c.tex1 >> 6) & 7;
        t.fixed_lod = c.tex1 & 1;
        t.max_level = std::min<int>((c.tex1 >> 2) & 7, 6);
        t.single_filter =
            (t.min_filter < 2 || t.max_level == 0) &&
            t.mag_linear == (t.min_filter == 1 || (t.min_filter >= 4 && t.min_filter <= 5));
        t.lod_scale = 1 << ((c.tex1 >> 19) & 3);
        t.lod_bias = (static_cast<int>(((c.tex1 >> 32) & 0xFFF) ^ 0x800) - 0x800) / 16.0f;
        const uint64_t ta = REG(R_TEXA);
        t.ta0 = ta & 255;
        t.aem = (ta >> 15) & 1;
        t.ta1 = (ta >> 32) & 255;
        const int tw = (c.tex0 >> 26) & 15, th = (c.tex0 >> 30) & 15;
        const uint64_t mip1 = REG(c.c ? R_MIPTBP1_2 : R_MIPTBP1_1);
        const uint64_t mip2 = REG(c.c ? R_MIPTBP2_2 : R_MIPTBP2_1);
        for (int i = 0; i <= t.max_level; ++i) {
            uint64_t bp = i == 0 ? c.tex0 : (i <= 3 ? mip1 : mip2) >> (((i - 1) % 3) * 20);
            TexLevel &level = t.levels[i];
            level.tbp = bp & 0x3FFF;
            level.tbw = std::max<uint32_t>((bp >> 14) & 63, 1);
            level.tbp_bytes = level.tbp << 8;
            level.page_row_stride = (level.tbw >> 1) << 13;
            level.w = 1 << std::max(0, tw - i);
            level.h = 1 << std::max(0, th - i);
            level.mask_u = level.w - 1;
            level.mask_v = level.h - 1;
            level.minu = ((c.clamp >> 4) & 0x3FF) >> i;
            level.maxu = ((c.clamp >> 14) & 0x3FF) >> i;
            level.minv = ((c.clamp >> 24) & 0x3FF) >> i;
            level.maxv = ((c.clamp >> 34) & 0x3FF) >> i;
            level.col_lut = level.w <= 256 ? kLinear8Cols256.data() : nullptr;
            if (level.h <= 64)
                level.row_hi_lut = kLinear8RowHi.data();
            else if (level.h <= 256 && level.page_row_stride == 8192u)
                level.row_hi_lut = kLinear8RowHi_S1.data();
            else if (level.h <= 256 && level.page_row_stride == 16384u)
                level.row_hi_lut = kLinear8RowHi_S2.data();
            else
                level.row_hi_lut = nullptr;
            const uint32_t pages_x = static_cast<uint32_t>(std::max(1, level.w >> 7));
            const uint32_t pages_y = static_cast<uint32_t>(std::max(1, level.h >> 6));
            const uint32_t span_bytes = (pages_y - 1u) * level.page_row_stride + (pages_x << 13);
            level.fast_repeat =
                level.col_lut && level.row_hi_lut && (level.tbp_bytes + span_bytes <= 0x400000u);
        }
    }
}

template <bool Blend16 = false, bool MaskDepth = false>
inline void write_color(const Target &, const Scanline &, int, int, uint32_t, __m128);

inline const uint32_t *sprite_palette(const Tex &tex, uint32_t *expanded) {
    if (tex.cps == PSMCT32)
        return tex.palette;
    const int entries = tex.psm == PSMT8 ? 256 : 16;
    for (int i = 0; i < entries; ++i)
        expanded[i] = texture_color(tex, i);
    return expanded;
}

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

DFS_FORCE_INLINE __m128 sample_linear8_level(const Tex &tex, int idx,
                                             const __m128 *DFS_RESTRICT palette_f, float u, float v,
                                             uint64_t &samples) {
    const TexLevel &l = tex.levels[idx];
    if (tex.wms == 0 && tex.wmt == 0 && l.fast_repeat) [[likely]]
        return linear8_repeat_level(l, palette_f, u, v, samples);
    return linear8_level(tex, l, palette_f, u, v, samples);
}

// One bilinear tap set read straight from the linear texels of a lifted level. The wrap modes are
// repeat and clamp, so every tap lands inside the lift and no swizzle address is built.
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

template <bool SourceOnly, bool Frame16, bool CheckZ, bool WriteZ, bool Depth16>
inline void draw_modulated_span(const Target &T, const Scanline &line,
                                const __m128 *DFS_RESTRICT palette_f, int x_start, int x_end, int y,
                                __m128 vc, __m128 vdc, double zf, double dz, float s, float t,
                                float q, float ds, float dt, float dq, bool uv, bool unit_alpha) {
    const __m128 vzero = _mm_setzero_ps();
    const __m128 v255 = _mm_set1_ps(255.f);
    const double zmax_d = static_cast<double>(T.zmax);
    [[maybe_unused]] uint16_t *DFS_RESTRICT const vram16 = vram16_ptr();
    const bool z_in_range = [&] {
        if constexpr (!(CheckZ || WriteZ))
            return true;
        const double zf_end = zf + static_cast<double>(x_end - x_start) * dz;
        return zf >= 0.0 && zf <= zmax_d && zf_end >= 0.0 && zf_end <= zmax_d;
    }();
    const bool fast_no_dither = SourceOnly && !T.dither && T.colclamp && !T.fba;
    const bool fast_repeat_level =
        T.tex.single_filter && T.tex.wms == 0 && T.tex.wmt == 0 && T.tex.levels[0].fast_repeat;
    alignas(16) __m128i dither_vec[4];
    if constexpr (SourceOnly) {
        if (T.dither) {
            const int *dr = T.dither_matrix[y & 3];
            dither_vec[0] = _mm_set1_epi32(dr[0]);
            dither_vec[1] = _mm_set1_epi32(dr[1]);
            dither_vec[2] = _mm_set1_epi32(dr[2]);
            dither_vec[3] = _mm_set1_epi32(dr[3]);
        }
    }
    uint64_t samples = 0, zfail = 0, drawn = 0;
    if constexpr (SourceOnly && Frame16) {
        if (fast_no_dither && z_in_range && !uv) [[likely]] {
            const float w0 = static_cast<float>(T.tex.levels[0].w);
            const float h0 = static_cast<float>(T.tex.levels[0].h);
            const uint32_t f_hbase = line.frame.half_base;
            const uint16_t *DFS_RESTRICT const f_hoff = line.frame.half_offsets;
            const uint32_t d_hbase = line.depth.half_base;
            const uint16_t *DFS_RESTRICT const d_hoff = line.depth.half_offsets;
            int x = x_start;
            if constexpr (Depth16 || (!CheckZ && !WriteZ)) {
                const __m128 vone = _mm_set1_ps(1.0f);
                const __m128 vw0 = _mm_set1_ps(w0);
                const __m128 vh0 = _mm_set1_ps(h0);
                if (fast_repeat_level) {
                    const __m128 vhalf = _mm_set1_ps(0.5f);
                    const __m128 vneg_lim = _mm_set1_ps(-1073741824.0f);
                    const __m128 vpos_lim = _mm_set1_ps(1073741824.0f);
                    const TexLevel &l0 = T.tex.levels[0];
                    const uint8_t *DFS_RESTRICT const base8 =
                        reinterpret_cast<const uint8_t *>(gs_vram) + l0.tbp_bytes;
                    const uint16_t *DFS_RESTRICT const cols = l0.col_lut;
                    const uint16_t *DFS_RESTRICT const rhi = l0.row_hi_lut;
                    const __m128i vmask_u = _mm_set1_epi32(l0.mask_u);
                    const __m128i vmask_v = _mm_set1_epi32(l0.mask_v);
                    const __m128i vones_i = _mm_set1_epi32(1);
                    for (; x + 3 <= x_end; x += 4) {
                        const __m128 vc0 = vc;
                        const __m128 vc1 = _mm_add_ps(vc0, vdc);
                        const __m128 vc2 = _mm_add_ps(vc1, vdc);
                        const __m128 vc3 = _mm_add_ps(vc2, vdc);
                        vc = _mm_add_ps(vc3, vdc);
                        const float s0 = s, s1 = s0 + ds, s2 = s1 + ds, s3 = s2 + ds;
                        s = s3 + ds;
                        const float t0 = t, t1 = t0 + dt, t2 = t1 + dt, t3 = t2 + dt;
                        t = t3 + dt;
                        const float q0 = q, q1 = q0 + dq, q2 = q1 + dq, q3 = q2 + dq;
                        q = q3 + dq;
                        uint32_t z4[4]{}, dhalf4[4]{};
                        int pass_mask = 0xF;
                        if constexpr (CheckZ || WriteZ) {
                            const double z0 = zf, z1 = z0 + dz, z2 = z1 + dz, z3 = z2 + dz;
                            zf = z3 + dz;
                            z4[0] = static_cast<uint32_t>(z0);
                            z4[1] = static_cast<uint32_t>(z1);
                            z4[2] = static_cast<uint32_t>(z2);
                            z4[3] = static_cast<uint32_t>(z3);
                            dhalf4[0] = (d_hbase + (((x + 0) >> 6) << 12) + d_hoff[(x + 0) & 63]) &
                                        0x1fffffu;
                            dhalf4[1] = (d_hbase + (((x + 1) >> 6) << 12) + d_hoff[(x + 1) & 63]) &
                                        0x1fffffu;
                            dhalf4[2] = (d_hbase + (((x + 2) >> 6) << 12) + d_hoff[(x + 2) & 63]) &
                                        0x1fffffu;
                            dhalf4[3] = (d_hbase + (((x + 3) >> 6) << 12) + d_hoff[(x + 3) & 63]) &
                                        0x1fffffu;
                            if constexpr (CheckZ) {
                                pass_mask = (z4[0] >= vram16[dhalf4[0]] ? 1 : 0) |
                                            (z4[1] >= vram16[dhalf4[1]] ? 2 : 0) |
                                            (z4[2] >= vram16[dhalf4[2]] ? 4 : 0) |
                                            (z4[3] >= vram16[dhalf4[3]] ? 8 : 0);
                                if (!pass_mask) {
                                    zfail += 4;
                                    continue;
                                }
                                zfail += static_cast<uint64_t>(
                                    4 - std::popcount(static_cast<unsigned>(pass_mask)));
                            }
                        }
                        const __m128 vs4 = _mm_set_ps(s3, s2, s1, s0);
                        const __m128 vt4 = _mm_set_ps(t3, t2, t1, t0);
                        const __m128 vq4 = _mm_set_ps(q3, q2, q1, q0);
                        const __m128 viq4 =
                            _mm_and_ps(_mm_cmpneq_ps(vq4, vzero), _mm_div_ps(vone, vq4));
                        const __m128 vu4 = _mm_mul_ps(_mm_mul_ps(vs4, viq4), vw0);
                        const __m128 vv4 = _mm_mul_ps(_mm_mul_ps(vt4, viq4), vh0);
                        const __m128 vcs[4] = {vc0, vc1, vc2, vc3};
                        const __m128 ok4 = _mm_and_ps(
                            _mm_and_ps(_mm_cmpge_ps(vu4, vneg_lim), _mm_cmple_ps(vu4, vpos_lim)),
                            _mm_and_ps(_mm_cmpge_ps(vv4, vneg_lim), _mm_cmple_ps(vv4, vpos_lim)));
                        if (_mm_movemask_ps(ok4) == 0xF) [[likely]] {
                            const __m128 vu_s = _mm_sub_ps(vu4, vhalf);
                            const __m128 vv_s = _mm_sub_ps(vv4, vhalf);
                            const __m128 vfx = _mm_floor_ps(vu_s);
                            const __m128 vfy = _mm_floor_ps(vv_s);
                            const __m128 vfu = _mm_sub_ps(vu_s, vfx);
                            const __m128 vfv = _mm_sub_ps(vv_s, vfy);
                            const __m128i vix = _mm_cvttps_epi32(vfx);
                            const __m128i viy = _mm_cvttps_epi32(vfy);
                            alignas(16) int x0_4[4], x1_4[4], y0_4[4], y1_4[4];
                            alignas(16) float fu_4[4], fv_4[4];
                            _mm_store_si128(reinterpret_cast<__m128i *>(x0_4),
                                            _mm_and_si128(vix, vmask_u));
                            _mm_store_si128(reinterpret_cast<__m128i *>(x1_4),
                                            _mm_and_si128(_mm_add_epi32(vix, vones_i), vmask_u));
                            _mm_store_si128(reinterpret_cast<__m128i *>(y0_4),
                                            _mm_and_si128(viy, vmask_v));
                            _mm_store_si128(reinterpret_cast<__m128i *>(y1_4),
                                            _mm_and_si128(_mm_add_epi32(viy, vones_i), vmask_v));
                            _mm_store_ps(fu_4, vfu);
                            _mm_store_ps(fv_4, vfv);
                            for (int k = 0; k < 4; ++k) {
                                if (!(pass_mask & (1 << k)))
                                    continue;
                                const __m128 tex = linear8_repeat_precomputed(
                                    base8, cols, rhi, palette_f, x0_4[k], x1_4[k], y0_4[k], y1_4[k],
                                    fu_4[k], fv_4[k], samples);
                                const auto scaled = _mm_mul_ps(tex, vcs[k]);
                                const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                                const int xk = x + k;
                                const uint32_t fhalf =
                                    (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                                write_source_only_half16(vram16, fhalf, color, unit_alpha);
                                if constexpr (WriteZ)
                                    vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                                ++drawn;
                            }
                            continue;
                        }
                        alignas(16) float u_4[4], v_4[4];
                        _mm_store_ps(u_4, vu4);
                        _mm_store_ps(v_4, vv4);
                        for (int k = 0; k < 4; ++k) {
                            if (!(pass_mask & (1 << k)))
                                continue;
                            float u = u_4[k], v = v_4[k];
                            __m128 tex;
                            if (!std::isfinite(u) || !std::isfinite(v)) [[unlikely]] {
                                tex = vzero;
                            } else {
                                u = std::clamp(u, -1073741824.0f, 1073741824.0f);
                                v = std::clamp(v, -1073741824.0f, 1073741824.0f);
                                tex = linear8_repeat_level(l0, palette_f, u, v, samples);
                            }
                            const auto scaled = _mm_mul_ps(tex, vcs[k]);
                            const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                            const int xk = x + k;
                            const uint32_t fhalf =
                                (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                            write_source_only_half16(vram16, fhalf, color, unit_alpha);
                            if constexpr (WriteZ)
                                vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                            ++drawn;
                        }
                    }
                } else {
                    const bool lifted_single = T.tex.lifted && T.tex.single_filter;
                    const __m128 vneg_lim = _mm_set1_ps(-1073741824.0f);
                    const __m128 vpos_lim = _mm_set1_ps(1073741824.0f);
                    const TexLevel &lift0 = T.tex.levels[0];
                    const bool lifted_axes = lifted_single && T.tex.wms <= 1 && T.tex.wmt <= 1;
                    const bool lifted_clamp_u = T.tex.wms == 1, lifted_clamp_v = T.tex.wmt == 1;
                    const uint32_t *DFS_RESTRICT const lift_texels = lift0.lift;
                    const size_t lift_w = static_cast<size_t>(lift0.w);
                    const __m128i vlift_wm1 = _mm_set1_epi32(lift0.w - 1);
                    const __m128i vlift_hm1 = _mm_set1_epi32(lift0.h - 1);
                    for (; x + 3 <= x_end; x += 4) {
                        const __m128 vc0 = vc;
                        const __m128 vc1 = _mm_add_ps(vc0, vdc);
                        const __m128 vc2 = _mm_add_ps(vc1, vdc);
                        const __m128 vc3 = _mm_add_ps(vc2, vdc);
                        vc = _mm_add_ps(vc3, vdc);
                        const float s0 = s, s1 = s0 + ds, s2 = s1 + ds, s3 = s2 + ds;
                        s = s3 + ds;
                        const float t0 = t, t1 = t0 + dt, t2 = t1 + dt, t3 = t2 + dt;
                        t = t3 + dt;
                        const float q0 = q, q1 = q0 + dq, q2 = q1 + dq, q3 = q2 + dq;
                        q = q3 + dq;
                        uint32_t z4[4]{}, dhalf4[4]{};
                        int pass_mask = 0xF;
                        if constexpr (CheckZ || WriteZ) {
                            const double z0 = zf, z1 = z0 + dz, z2 = z1 + dz, z3 = z2 + dz;
                            zf = z3 + dz;
                            z4[0] = static_cast<uint32_t>(z0);
                            z4[1] = static_cast<uint32_t>(z1);
                            z4[2] = static_cast<uint32_t>(z2);
                            z4[3] = static_cast<uint32_t>(z3);
                            dhalf4[0] = (d_hbase + (((x + 0) >> 6) << 12) + d_hoff[(x + 0) & 63]) &
                                        0x1fffffu;
                            dhalf4[1] = (d_hbase + (((x + 1) >> 6) << 12) + d_hoff[(x + 1) & 63]) &
                                        0x1fffffu;
                            dhalf4[2] = (d_hbase + (((x + 2) >> 6) << 12) + d_hoff[(x + 2) & 63]) &
                                        0x1fffffu;
                            dhalf4[3] = (d_hbase + (((x + 3) >> 6) << 12) + d_hoff[(x + 3) & 63]) &
                                        0x1fffffu;
                            if constexpr (CheckZ) {
                                pass_mask = (z4[0] >= vram16[dhalf4[0]] ? 1 : 0) |
                                            (z4[1] >= vram16[dhalf4[1]] ? 2 : 0) |
                                            (z4[2] >= vram16[dhalf4[2]] ? 4 : 0) |
                                            (z4[3] >= vram16[dhalf4[3]] ? 8 : 0);
                                if (!pass_mask) {
                                    zfail += 4;
                                    continue;
                                }
                                zfail += static_cast<uint64_t>(
                                    4 - std::popcount(static_cast<unsigned>(pass_mask)));
                            }
                        }
                        const __m128 vs4 = _mm_set_ps(s3, s2, s1, s0);
                        const __m128 vt4 = _mm_set_ps(t3, t2, t1, t0);
                        const __m128 vq4 = _mm_set_ps(q3, q2, q1, q0);
                        const __m128 viq4 =
                            _mm_and_ps(_mm_cmpneq_ps(vq4, vzero), _mm_div_ps(vone, vq4));
                        const __m128 vu4 = _mm_mul_ps(_mm_mul_ps(vs4, viq4), vw0);
                        const __m128 vv4 = _mm_mul_ps(_mm_mul_ps(vt4, viq4), vh0);
                        const __m128 vcs[4] = {vc0, vc1, vc2, vc3};
                        alignas(16) float u_4[4], v_4[4];
                        const float q_4[4] = {q0, q1, q2, q3};
                        _mm_store_ps(u_4, vu4);
                        _mm_store_ps(v_4, vv4);
                        // A lifted single level texture with all four coordinates finite and
                        // inside the clamp range reads its taps with no per pixel checks. The
                        // clamp is the identity there, so the texel is the one the generic
                        // sampler returns.
                        const bool lifted_direct =
                            lifted_single &&
                            _mm_movemask_ps(_mm_and_ps(_mm_and_ps(_mm_cmpge_ps(vu4, vneg_lim),
                                                                  _mm_cmple_ps(vu4, vpos_lim)),
                                                       _mm_and_ps(_mm_cmpge_ps(vv4, vneg_lim),
                                                                  _mm_cmple_ps(vv4, vpos_lim)))) ==
                                0xF;
                        // The floor, the wrap and the four tap indices of the whole group come out
                        // of vector math, and each lane then reads its taps from the lift.
                        alignas(16) int lx0[4], lx1[4], ly0[4], ly1[4];
                        alignas(16) float lfu[4], lfv[4];
                        if (lifted_direct && lifted_axes) {
                            const __m128 vu_s = _mm_sub_ps(vu4, _mm_set1_ps(0.5f));
                            const __m128 vv_s = _mm_sub_ps(vv4, _mm_set1_ps(0.5f));
                            const __m128 vfx = _mm_floor_ps(vu_s);
                            const __m128 vfy = _mm_floor_ps(vv_s);
                            _mm_store_ps(lfu, _mm_sub_ps(vu_s, vfx));
                            _mm_store_ps(lfv, _mm_sub_ps(vv_s, vfy));
                            const __m128i vix = _mm_cvttps_epi32(vfx);
                            const __m128i viy = _mm_cvttps_epi32(vfy);
                            const __m128i vone_i = _mm_set1_epi32(1);
                            const __m128i vix1 = _mm_add_epi32(vix, vone_i);
                            const __m128i viy1 = _mm_add_epi32(viy, vone_i);
                            __m128i wx0, wx1, wy0, wy1;
                            if (lifted_clamp_u) {
                                wx0 = _mm_min_epi32(_mm_max_epi32(vix, _mm_setzero_si128()),
                                                    vlift_wm1);
                                wx1 = _mm_min_epi32(_mm_max_epi32(vix1, _mm_setzero_si128()),
                                                    vlift_wm1);
                            } else {
                                wx0 = _mm_and_si128(vix, vlift_wm1);
                                wx1 = _mm_and_si128(vix1, vlift_wm1);
                            }
                            if (lifted_clamp_v) {
                                wy0 = _mm_min_epi32(_mm_max_epi32(viy, _mm_setzero_si128()),
                                                    vlift_hm1);
                                wy1 = _mm_min_epi32(_mm_max_epi32(viy1, _mm_setzero_si128()),
                                                    vlift_hm1);
                            } else {
                                wy0 = _mm_and_si128(viy, vlift_hm1);
                                wy1 = _mm_and_si128(viy1, vlift_hm1);
                            }
                            _mm_store_si128(reinterpret_cast<__m128i *>(lx0), wx0);
                            _mm_store_si128(reinterpret_cast<__m128i *>(lx1), wx1);
                            _mm_store_si128(reinterpret_cast<__m128i *>(ly0), wy0);
                            _mm_store_si128(reinterpret_cast<__m128i *>(ly1), wy1);
                            // Four pixels with a fractional u and v on every lane and no Z fail
                            // take the channel major path. Its float steps are the ones bilinear_f
                            // and the scalar modulate, clamp and pack take, so the 16 bit result is
                            // the same. A lane with fu or fv of 0 keeps the scalar two tap form.
                            const __m128 vfu_l = _mm_load_ps(lfu);
                            const __m128 vfv_l = _mm_load_ps(lfv);
                            if (pass_mask == 0xF &&
                                _mm_movemask_ps(_mm_or_ps(_mm_cmpeq_ps(vfu_l, vzero),
                                                          _mm_cmpeq_ps(vfv_l, vzero))) == 0) {
                                const auto tap = [&](const int *xs, const int *ys) {
                                    return _mm_set_epi32(
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[3]) * lift_w +
                                                        xs[3]]),
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[2]) * lift_w +
                                                        xs[2]]),
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[1]) * lift_w +
                                                        xs[1]]),
                                        static_cast<int>(
                                            lift_texels[static_cast<size_t>(ys[0]) * lift_w +
                                                        xs[0]]));
                                };
                                const __m128i t00 = tap(lx0, ly0), t10 = tap(lx1, ly0);
                                const __m128i t01 = tap(lx0, ly1), t11 = tap(lx1, ly1);
                                const __m128i vff = _mm_set1_epi32(255);
                                __m128 c4[4];
                                for (int ch = 0; ch < 4; ++ch) {
                                    // The count sits in a register because NEON wants an immediate
                                    // for the constant form and ch is a loop variable.
                                    const __m128i sh = _mm_cvtsi32_si128(ch * 8);
                                    const __m128 p00 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t00, sh), vff));
                                    const __m128 p10 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t10, sh), vff));
                                    const __m128 p01 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t01, sh), vff));
                                    const __m128 p11 =
                                        _mm_cvtepi32_ps(_mm_and_si128(_mm_srl_epi32(t11, sh), vff));
                                    const __m128 top =
                                        _mm_add_ps(p00, _mm_mul_ps(_mm_sub_ps(p10, p00), vfu_l));
                                    const __m128 bot =
                                        _mm_add_ps(p01, _mm_mul_ps(_mm_sub_ps(p11, p01), vfu_l));
                                    c4[ch] =
                                        _mm_add_ps(top, _mm_mul_ps(_mm_sub_ps(bot, top), vfv_l));
                                }
                                __m128 m0 = vc0, m1 = vc1, m2 = vc2, m3 = vc3;
                                _MM_TRANSPOSE4_PS(m0, m1, m2, m3);
                                const __m128 mods[4] = {m0, m1, m2, m3};
                                __m128i ci[4];
                                for (int ch = 0; ch < 4; ++ch)
                                    c4[ch] = _mm_min_ps(
                                        _mm_max_ps(_mm_mul_ps(c4[ch], mods[ch]), vzero), v255);
                                const __m128i ai = _mm_cvttps_epi32(c4[3]);
                                if (unit_alpha) {
                                    for (int ch = 0; ch < 3; ++ch)
                                        ci[ch] = _mm_cvttps_epi32(c4[ch]);
                                } else {
                                    const __m128 weight =
                                        _mm_mul_ps(_mm_cvtepi32_ps(ai), _mm_set1_ps(1.f / 128));
                                    for (int ch = 0; ch < 3; ++ch)
                                        ci[ch] = _mm_cvttps_epi32(_mm_mul_ps(c4[ch], weight));
                                }
                                for (int ch = 0; ch < 3; ++ch)
                                    ci[ch] = _mm_min_epi32(ci[ch], vff);
                                const __m128i rgba4 =
                                    _mm_or_si128(_mm_or_si128(ci[0], _mm_slli_epi32(ci[1], 8)),
                                                 _mm_or_si128(_mm_slli_epi32(ci[2], 16),
                                                              _mm_slli_epi32(ai, 24)));
                                alignas(16) uint32_t px4[4];
                                _mm_store_si128(reinterpret_cast<__m128i *>(px4), rgba4);
                                for (int k = 0; k < 4; ++k) {
                                    const int xk = x + k;
                                    const uint32_t fhalf =
                                        (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                                    vram16[fhalf] = static_cast<uint16_t>(pack_rgba16(px4[k]));
                                    if constexpr (WriteZ)
                                        vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                                }
                                samples += 16;
                                drawn += 4;
                                continue;
                            }
                        }
                        for (int k = 0; k < 4; ++k) {
                            if (!(pass_mask & (1 << k)))
                                continue;
                            __m128 tex;
                            if (lifted_direct && lifted_axes) {
                                const float fu = lfu[k], fv = lfv[k];
                                const size_t row0 = static_cast<size_t>(ly0[k]) * lift_w;
                                const uint32_t first = lift_texels[row0 + lx0[k]];
                                if (fu == 0 || fv == 0) [[unlikely]] {
                                    const float fraction = fu + fv;
                                    samples += fraction ? 2 : 3;
                                    if (!fraction) {
                                        tex = channels(first);
                                    } else {
                                        const int x1 = fu != 0 ? lx1[k] : lx0[k];
                                        const int y1 = fv != 0 ? ly1[k] : ly0[k];
                                        tex = linear2(
                                            first,
                                            lift_texels[static_cast<size_t>(y1) * lift_w + x1],
                                            fraction);
                                    }
                                } else {
                                    const size_t row1 = static_cast<size_t>(ly1[k]) * lift_w;
                                    samples += 4;
                                    tex = bilinear(first, lift_texels[row0 + lx1[k]],
                                                   lift_texels[row1 + lx0[k]],
                                                   lift_texels[row1 + lx1[k]], fu, fv);
                                }
                            } else if (lifted_direct) {
                                tex = sample_lifted_level(T.tex, T.tex.levels[0], u_4[k], v_4[k],
                                                          samples);
                            } else {
                                tex = sample_linear8_uv(T.tex, palette_f, u_4[k], v_4[k], q_4[k],
                                                        false, samples);
                            }
                            const auto scaled = _mm_mul_ps(tex, vcs[k]);
                            const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                            const int xk = x + k;
                            const uint32_t fhalf =
                                (f_hbase + ((xk >> 6) << 12) + f_hoff[xk & 63]) & 0x1fffffu;
                            write_source_only_half16(vram16, fhalf, color, unit_alpha);
                            if constexpr (WriteZ)
                                vram16[dhalf4[k]] = static_cast<uint16_t>(z4[k]);
                            ++drawn;
                        }
                    }
                }
            }
            for (; x <= x_end; ++x) {
                [[maybe_unused]] uint32_t z = 0;
                [[maybe_unused]] uint32_t dhalf = 0;
                [[maybe_unused]] GsPixelLocation dloc{};
                if constexpr (CheckZ || WriteZ) {
                    z = static_cast<uint32_t>(zf);
                    if constexpr (Depth16)
                        dhalf = (d_hbase + ((x >> 6) << 12) + d_hoff[x & 63]) & 0x1fffffu;
                    else
                        dloc = line.depth.at(x);
                }
                bool pass = true;
                if constexpr (CheckZ) {
                    const uint32_t old_z =
                        Depth16 ? vram16[dhalf] : ((gs_vram[dloc.word] >> dloc.shift) & dloc.mask);
                    if (z < old_z) {
                        ++zfail;
                        pass = false;
                    }
                }
                if (pass) {
                    __m128 tex;
                    if (fast_repeat_level) {
                        const float iq = inverse_q(q);
                        float u = s * iq * w0;
                        float v = t * iq * h0;
                        if (!std::isfinite(u) || !std::isfinite(v)) [[unlikely]] {
                            tex = vzero;
                        } else {
                            u = std::clamp(u, -1073741824.0f, 1073741824.0f);
                            v = std::clamp(v, -1073741824.0f, 1073741824.0f);
                            tex = linear8_repeat_level(T.tex.levels[0], palette_f, u, v, samples);
                        }
                    } else {
                        tex = sample_linear8(T.tex, palette_f, s, t, q, false, samples);
                    }
                    const auto scaled = _mm_mul_ps(tex, vc);
                    const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
                    const uint32_t fhalf =
                        (f_hbase + ((x >> 6) << 12) + f_hoff[x & 63]) & 0x1fffffu;
                    write_source_only_half16(vram16, fhalf, color, unit_alpha);
                    if constexpr (WriteZ) {
                        if constexpr (Depth16)
                            vram16[dhalf] = static_cast<uint16_t>(z);
                        else
                            store_pixel(dloc, z);
                    }
                    ++drawn;
                }
                vc = _mm_add_ps(vc, vdc);
                if constexpr (CheckZ || WriteZ)
                    zf += dz;
                s += ds;
                t += dt;
                q += dq;
            }
            g_texture_samples += samples;
            g_ztest_fail += zfail;
            gs_pixels_drawn += drawn;
            g_blended += drawn;
            return;
        }
    }
    const uint32_t d_hbase = line.depth.half_base;
    const uint16_t *DFS_RESTRICT const d_hoff = line.depth.half_offsets;
    for (int x = x_start; x <= x_end; ++x) {
        [[maybe_unused]] uint32_t z = 0;
        [[maybe_unused]] uint32_t dhalf = 0;
        [[maybe_unused]] GsPixelLocation dloc{};
        if constexpr (CheckZ || WriteZ) {
            const double zc = z_in_range ? zf : (zf < 0.0 ? 0.0 : (zf > zmax_d ? zmax_d : zf));
            z = static_cast<uint32_t>(zc);
            if constexpr (Depth16)
                dhalf = (d_hbase + ((x >> 6) << 12) + d_hoff[x & 63]) & 0x1fffffu;
            else
                dloc = line.depth.at(x);
        }
        bool pass = true;
        if constexpr (CheckZ) {
            const uint32_t old_z =
                Depth16 ? vram16[dhalf] : ((gs_vram[dloc.word] >> dloc.shift) & dloc.mask);
            if (z < old_z) {
                ++zfail;
                pass = false;
            }
        }
        if (pass) {
            const auto tex = sample_linear8(T.tex, palette_f, s, t, q, uv, samples);
            const auto scaled = _mm_mul_ps(tex, vc);
            const auto color = _mm_min_ps(_mm_max_ps(scaled, vzero), v255);
            if constexpr (SourceOnly) {
                if (fast_no_dither)
                    write_source_only<Frame16, true>(T, line, x, dither_vec, vram16, color);
                else
                    write_source_only<Frame16, false>(T, line, x, dither_vec, vram16, color);
                if constexpr (WriteZ) {
                    if constexpr (Depth16)
                        vram16[dhalf] = static_cast<uint16_t>(z);
                    else
                        store_pixel(dloc, z);
                }
                ++drawn;
            } else if constexpr (Frame16) {
                if (T.abe) {
                    write_color<true, true>(T, line, x, y, z, color);
                    if constexpr (WriteZ) {
                        if constexpr (Depth16)
                            vram16[dhalf] = static_cast<uint16_t>(z);
                        else
                            store_pixel(dloc, z);
                    }
                    ++drawn;
                } else {
                    write_color<false, true>(T, line, x, y, z, color);
                    if constexpr (WriteZ) {
                        if constexpr (Depth16)
                            vram16[dhalf] = static_cast<uint16_t>(z);
                        else
                            store_pixel(dloc, z);
                    }
                }
            } else {
                write_color<false, true>(T, line, x, y, z, color);
                if constexpr (WriteZ) {
                    if constexpr (Depth16)
                        vram16[dhalf] = static_cast<uint16_t>(z);
                    else
                        store_pixel(dloc, z);
                }
            }
        }
        vc = _mm_add_ps(vc, vdc);
        if constexpr (CheckZ || WriteZ)
            zf += dz;
        s += ds;
        t += dt;
        q += dq;
    }
    g_texture_samples += samples;
    g_ztest_fail += zfail;
    if constexpr (SourceOnly) {
        gs_pixels_drawn += drawn;
        g_blended += drawn;
    } else if constexpr (Frame16) {
        if (T.abe) {
            gs_pixels_drawn += drawn;
            g_blended += drawn;
        }
    }
}

// ---- triangles ----
inline double edge(double ax, double ay, double bx, double by, double px, double py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

// Clip a scanline to one edge. An exclusive edge needs at least one unit
// of area in the GS's 1/16-pixel coordinate grid.
bool clip_edge(double value, double step, bool inclusive, int &first, int &last) {
    const double limit = inclusive ? 0 : 1.0 / 256;
    if (step > 0)
        first = std::max(first, (int)std::ceil((limit - value) / step));
    else if (step < 0)
        last = std::min(last, (int)std::floor((limit - value) / step));
    else if (value < limit)
        return false;
    return first <= last;
}

void draw_triangle(const Ctx &c, const Vtx &v0, const Vtx &v1, const Vtx &v2, bool gouraud,
                   bool tme, bool abe, bool fge) {
    Target T = make_target(c, tme, abe, fge);
    double area = edge(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
    if (area == 0)
        return;
    double minx = std::min({v0.x, v1.x, v2.x}), maxx = std::max({v0.x, v1.x, v2.x});
    double miny = std::min({v0.y, v1.y, v2.y}), maxy = std::max({v0.y, v1.y, v2.y});
    int x0 = std::max((int)std::ceil(minx - 0.5), T.sx0),
        x1 = std::min((int)std::floor(maxx - 0.5), T.sx1);
    int y0 = std::max((int)std::ceil(miny - 0.5), T.sy0),
        y1 = std::min((int)std::floor(maxy - 0.5), T.sy1);
    if (x1 < x0 || y1 < y0)
        return;
    const Vtx *flat = &v2;
    // the sign of the area gives the winding. Edge tests use the same sign.
    double sgn = area > 0 ? 1.0 : -1.0;
    auto topleft = [&](double ax, double ay, double bx, double by) {
        double dx = (bx - ax) * sgn, dy = (by - ay) * sgn;
        return (dy < 0) || (dy == 0 && dx > 0); // bias for the pixels exactly on the edge
    };
    bool tl0 = topleft(v1.x, v1.y, v2.x, v2.y), tl1 = topleft(v2.x, v2.y, v0.x, v0.y),
         tl2 = topleft(v0.x, v0.y, v1.x, v1.y);
    const double sx0 = (v1.y - v2.y) * sgn, sx1 = (v2.y - v0.y) * sgn, sx2 = (v0.y - v1.y) * sgn;
    const double inv_area = 1.0 / std::fabs(area);
    const float db0 = (float)(sx0 * inv_area), db1 = (float)(sx1 * inv_area),
                db2 = (float)(sx2 * inv_area);
    const float dr = gouraud ? (db0 * v0.r + db1 * v1.r + db2 * v2.r) : 0.0f;
    const float dg = gouraud ? (db0 * v0.g + db1 * v1.g + db2 * v2.g) : 0.0f;
    const float db = gouraud ? (db0 * v0.b + db1 * v1.b + db2 * v2.b) : 0.0f;
    const float da = gouraud ? (db0 * v0.a + db1 * v1.a + db2 * v2.a) : 0.0f;
    const double dz = sx0 * inv_area * (double)v0.z + sx1 * inv_area * (double)v1.z +
                      sx2 * inv_area * (double)v2.z;
    const float ds = tme ? (db0 * v0.s + db1 * v1.s + db2 * v2.s) : 0.0f;
    const float dt = tme ? (db0 * v0.t + db1 * v1.t + db2 * v2.t) : 0.0f;
    const float dq = (tme && !v2.uv) ? (db0 * v0.q + db1 * v1.q + db2 * v2.q) : 0.0f;
    const float df = fge ? (db0 * v0.f + db1 * v1.f + db2 * v2.f) : 0.0f;
    const bool linear_mips =
        T.tex.single_filter
            ? T.tex.mag_linear
            : (T.tex.mag_linear && (T.tex.min_filter == 4 || T.tex.min_filter == 5));
    const bool source_only =
        abe && !T.pabe && T.ab_a == 0 && T.ab_b == 2 && T.ab_c == 0 && T.ab_d == 2;
    const bool dst_blend =
        abe && !T.pabe && T.ab_a == 0 && (T.ab_b == 1 || T.ab_b == 2) && T.ab_c == 0 && T.ab_d == 1;
    // A lifted texture reads its linear texels in the same span, repeat and clamp wraps only.
    const bool lifted_span = T.tex.lifted && T.tex.wms <= 1 && T.tex.wmt <= 1;
    const bool modulated = tme && (lifted_span || (!T.tex.lifted && T.tex.psm == PSMT8)) &&
                           linear_mips && T.tex.tfx == 0 && T.tex.tcc && !fge && !T.ate &&
                           !T.date && !T.fbmask && (T.fpsm == PSMCT16 || T.fpsm == PSMCT32) &&
                           (!abe || source_only || dst_blend) &&
                           (!T.zte || T.ztst == 2 || T.ztst == 1);
    const bool check_gequal = T.zte && T.ztst == 2;
    const bool write_z = !T.zmsk;
    const bool frame16 = T.fpsm == PSMCT16;
    const bool depth16 = T.zpsm == PSMZ16 || T.zpsm == PSMZ16S;
    const __m128 vinv128 = _mm_set1_ps(1.f / 128);
    const __m128 vdc = _mm_mul_ps(_mm_set_ps(da, db, dg, dr), vinv128);
    alignas(16) __m128 expanded[256];
    bool palette_alpha128 = false;
    const __m128 *palette =
        modulated && !T.tex.lifted ? sprite_palette_f(T.tex, expanded, &palette_alpha128) : nullptr;
    const bool tri_unit_alpha = palette_alpha128 && !gouraud && flat->a == 128.0f;
    const bool check_gouraud_unit = palette_alpha128 && gouraud;
    for (int y = y0; y <= y1; ++y) {
        const double px = x0 + 0.5, py = y + 0.5;
        double w0 = edge(v1.x, v1.y, v2.x, v2.y, px, py) * sgn;
        double w1 = edge(v2.x, v2.y, v0.x, v0.y, px, py) * sgn;
        double w2 = edge(v0.x, v0.y, v1.x, v1.y, px, py) * sgn;
        int first = 0, last = x1 - x0;
        if (!clip_edge(w0, sx0, tl0, first, last) || !clip_edge(w1, sx1, tl1, first, last) ||
            !clip_edge(w2, sx2, tl2, first, last))
            continue;
        w0 += first * sx0;
        w1 += first * sx1;
        w2 += first * sx2;
        const float b0 = (float)(w0 * inv_area), b1 = (float)(w1 * inv_area),
                    b2 = (float)(w2 * inv_area);
        float r = gouraud ? (b0 * v0.r + b1 * v1.r + b2 * v2.r) : flat->r;
        float g = gouraud ? (b0 * v0.g + b1 * v1.g + b2 * v2.g) : flat->g;
        float b = gouraud ? (b0 * v0.b + b1 * v1.b + b2 * v2.b) : flat->b;
        float a = gouraud ? (b0 * v0.a + b1 * v1.a + b2 * v2.a) : flat->a;
        double zf = (w0 * inv_area) * (double)v0.z + (w1 * inv_area) * (double)v1.z +
                    (w2 * inv_area) * (double)v2.z;
        float s = tme ? (b0 * v0.s + b1 * v1.s + b2 * v2.s) : 0.0f;
        float t = tme ? (b0 * v0.t + b1 * v1.t + b2 * v2.t) : 0.0f;
        float q = (tme && !v2.uv) ? (b0 * v0.q + b1 * v1.q + b2 * v2.q) : 1.0f;
        float f = fge ? (b0 * v0.f + b1 * v1.f + b2 * v2.f) : 0.0f;
        const Scanline line(T, y, !modulated || check_gequal || write_z);
        // GS coordinates are multiples of 1/16, so scanline stepping is exact.
        if (modulated) {
            const __m128 vc = _mm_mul_ps(_mm_set_ps(a, b, g, r), vinv128);
            const int xs = x0 + first, xe = x0 + last;
            bool unit_alpha = tri_unit_alpha;
            if (check_gouraud_unit) {
                const float a_end = a + static_cast<float>(xe - xs) * da;
                unit_alpha = (da >= -3.5e-6f && a >= 128.0f && a_end < 128.95f) ||
                             (da < -3.5e-6f && a < 129.0f && a_end >= 128.05f);
            }
            if (source_only && frame16) {
                if (check_gequal && write_z && depth16) {
                    draw_modulated_span<true, true, true, true, true>(T, line, palette, xs, xe, y,
                                                                      vc, vdc, zf, dz, s, t, q, ds,
                                                                      dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal && write_z) {
                    draw_modulated_span<true, true, true, true, false>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal && depth16) {
                    draw_modulated_span<true, true, true, false, true>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<true, true, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z && depth16) {
                    draw_modulated_span<true, true, false, true, true>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<true, true, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<true, true, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            } else if (source_only) {
                if (check_gequal && write_z) {
                    draw_modulated_span<true, false, true, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<true, false, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<true, false, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<true, false, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            } else if (frame16) {
                if (check_gequal && write_z && depth16) {
                    draw_modulated_span<false, true, true, true, true>(T, line, palette, xs, xe, y,
                                                                       vc, vdc, zf, dz, s, t, q, ds,
                                                                       dt, dq, v2.uv, unit_alpha);
                } else if (check_gequal && write_z) {
                    draw_modulated_span<false, true, true, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal && depth16) {
                    draw_modulated_span<false, true, true, false, true>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<false, true, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z && depth16) {
                    draw_modulated_span<false, true, false, true, true>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<false, true, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<false, true, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            } else {
                if (check_gequal && write_z) {
                    draw_modulated_span<false, false, true, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (check_gequal) {
                    draw_modulated_span<false, false, true, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else if (write_z) {
                    draw_modulated_span<false, false, false, true, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                } else {
                    draw_modulated_span<false, false, false, false, false>(
                        T, line, palette, xs, xe, y, vc, vdc, zf, dz, s, t, q, ds, dt, dq, v2.uv,
                        unit_alpha);
                }
            }
        } else {
            for (int x = x0 + first; x <= x0 + last; ++x) {
                uint32_t z = zf < 0 ? 0 : (zf > 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)zf);
                put_vertex_pixel(T, line, x, y, z, r, g, b, a, f, s, t, q, v2.uv);
                r += dr;
                g += dg;
                b += db;
                a += da;
                zf += dz;
                s += ds;
                t += dt;
                q += dq;
                f += df;
            }
        }
    }
}

// Split sprite texture addresses into axes so even PSMT4 can reuse the
// horizontal taps. Never cache colors across framebuffer writes.
struct FilterAxis {
    uint32_t lo, hi;
    float fraction;
};

template <class Address> FilterAxis filter_axis(float coord, bool linear, Address address) {
    const float center = std::clamp(coord, -1073741824.0f, 1073741824.0f) - (linear ? 0.5f : 0.f);
    const int i = static_cast<int>(std::floor(center));
    const float fraction = linear ? center - i : 0.f;
    const uint32_t lo = address(i);
    return {lo, fraction ? address(i + 1) : lo, fraction};
}

inline uint32_t texture_offset(GsPixelLocation loc) {
    // Use byte addresses directly for the frequent 8-bit palette lookup.
    if (loc.mask == 255)
        return 4 * loc.word + loc.shift / 8;
    return 8 * loc.word + loc.shift / 4;
}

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

inline bool simple_sprite(const Target &t) {
    return (t.fpsm == PSMCT16 || t.fpsm == PSMCT32) && !t.fbmask && !t.fge && !t.date &&
           (!t.ate || t.afail == 0) && (!t.zte || t.ztst == 1) && (!t.tme || t.tex.tfx <= 1) &&
           (!t.abe ||
            (!t.pabe && t.ab_a == 0 && (t.ab_b == 1 || t.ab_b == 2) && t.ab_c == 0 && t.ab_d == 1));
}

inline __m128i expand_rgb555(__m128i v) {
    const auto r = _mm_slli_epi32(_mm_and_si128(v, _mm_set1_epi32(31)), 3);
    const auto g = _mm_slli_epi32(_mm_and_si128(v, _mm_set1_epi32(31 << 5)), 6);
    const auto b = _mm_slli_epi32(_mm_and_si128(v, _mm_set1_epi32(31 << 10)), 9);
    const auto rgb = _mm_or_si128(_mm_or_si128(r, g), b);
    const auto low = _mm_and_si128(_mm_srli_epi32(rgb, 5), _mm_set1_epi32(0x070707));
    return _mm_or_si128(_mm_or_si128(rgb, low), _mm_set1_epi32(0xff000000));
}

template <bool Blend16, bool MaskDepth>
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

// One blended modulated sprite row onto a 16-bit frame for the Cs*As+Cd and (Cs-Cd)*As+Cd
// equations. Every state flag is hoisted out of the pixel loop and the math matches
// write_color<true, true> operation for operation, so the stored halfword is identical.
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

// A complete 16-bit block row owns both halves of eight words. Only
// combine the writes when neither texture nor depth can observe their order.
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

void draw_line(const Ctx &c, const Vtx &a, const Vtx &b, bool gouraud, bool tme, bool abe,
               bool fge) {
    Target T = make_target(c, tme, abe, fge);
    float dx = b.x - a.x, dy = b.y - a.y;
    int n = (int)std::ceil(std::max(std::fabs(dx), std::fabs(dy)));
    if (n < 1)
        n = 1;
    for (int i = 0; i <= n; ++i) {
        float k = (float)i / n;
        int x = (int)std::floor(a.x + dx * k), y = (int)std::floor(a.y + dy * k);
        if (!in_scissor(T, x, y))
            continue;
        float r = gouraud ? a.r + (b.r - a.r) * k : b.r, g = gouraud ? a.g + (b.g - a.g) * k : b.g,
              bl = gouraud ? a.b + (b.b - a.b) * k : b.b,
              al = gouraud ? a.a + (b.a - a.a) * k : b.a;
        double zf = (double)a.z + ((double)b.z - (double)a.z) * k;
        put_vertex_pixel(T, Scanline(T, y), x, y, zf < 0 ? 0 : (uint32_t)zf, r, g, bl, al,
                         a.f + (b.f - a.f) * k, a.s + (b.s - a.s) * k, a.t + (b.t - a.t) * k,
                         a.q + (b.q - a.q) * k, b.uv);
    }
}
} // namespace

void draw_prim_changed() {
    g_n = 0;
}

size_t gs_lift_entries() {
    return g_lift.size();
}

uint32_t gs_lift_handle(int ctx, int level) {
    Tex t{};
    setup_tex(t, context_of(ctx));
    g_dirty_n = 0;
    const uint32_t *texels = nullptr;
    if (level < 0 || level > t.max_level)
        return dfs::renderer::kNoTexture;
    return lift_level(t, t.levels[level], texels);
}

uint32_t gs_guest_texel(int ctx, int level, int x, int y) {
    Tex t{};
    setup_tex(t, context_of(ctx));
    const TexLevel &l = t.levels[level];
    return texture_color(t, gs_px_read(t.psm, l.tbp, l.tbw, x, y));
}

void draw_vertex_kick(int reg, bool kick) {
    Ctx c = context();
    uint64_t xyz = REG(reg);
    Vtx v;
    int ofx = (int)(c.xyoffset & 0xFFFF), ofy = (int)((c.xyoffset >> 32) & 0xFFFF);
    v.x = ((int)(xyz & 0xFFFF) - ofx) / 16.0f;
    v.y = ((int)((xyz >> 16) & 0xFFFF) - ofy) / 16.0f;
    bool zf = (reg == R_XYZF2 || reg == R_XYZF3);
    v.z = zf ? (uint32_t)((xyz >> 32) & 0xFFFFFF) : (uint32_t)(xyz >> 32);
    v.f = zf ? (float)(xyz >> 56) : (float)(REG(R_FOG) >> 56);
    uint64_t rg = REG(R_RGBAQ);
    v.r = (float)(rg & 255);
    v.g = (float)((rg >> 8) & 255);
    v.b = (float)((rg >> 16) & 255);
    v.a = (float)((rg >> 24) & 255);
    uint32_t qb = (uint32_t)(rg >> 32);
    std::memcpy(&v.q, &qb, 4);
    bool fst = (c.prim >> 8) & 1;
    v.uv = fst;
    if (fst) {
        uint64_t uv = REG(R_UV);
        v.s = (float)(uv & 0x3FFF) / 16.0f;
        v.t = (float)((uv >> 16) & 0x3FFF) / 16.0f;
        v.q = 1.0f;
    } else {
        uint64_t st = REG(R_ST);
        uint32_t sb = (uint32_t)st, tb = (uint32_t)(st >> 32);
        std::memcpy(&v.s, &sb, 4);
        std::memcpy(&v.t, &tb, 4);
    }
    int type = (int)(c.prim & 7);
    bool gouraud = (c.prim >> 3) & 1, tme = (c.prim >> 4) & 1, fge = (c.prim >> 5) & 1,
         abe = (c.prim >> 6) & 1;
    // the queue
    int need = (type == 0) ? 1 : (type == 1 || type == 2 || type == 6) ? 2 : 3;
    if (g_n < need)
        g_q[g_n++] = v;
    else { // strips and fans shift
        if (type == 2) {
            g_q[0] = g_q[1];
            g_q[1] = v;
        } else if (type == 4) {
            g_q[0] = g_q[1];
            g_q[1] = g_q[2];
            g_q[2] = v;
        } else if (type == 5) {
            g_q[1] = g_q[2];
            g_q[2] = v;
        } else {
            g_n = 0;
            g_q[g_n++] = v;
        }
    }
    if (g_n < need || !kick)
        return;
    record_fbp_field(c);
    note_draw_writes(c);
    ++gs_prims_drawn;
    ++g_kinds[type];
    gs_prim_kinds[type & 7]++;
    if (tme && g_clut_valid[c.c] == false)
        load_clut(c.c, c.tex0);
    switch (type) {
    case 0: {
        const Target T = make_target(c, tme, abe, fge);
        const Vtx &point = g_q[0];
        int x = (int)std::floor(point.x), y = (int)std::floor(point.y);
        if (in_scissor(T, x, y))
            put_vertex_pixel(T, Scanline(T, y), x, y, point.z, point.r, point.g, point.b, point.a,
                             point.f, point.s, point.t, point.q, point.uv);
        g_n = 0;
        break;
    }
    case 1:
        draw_line(c, g_q[0], g_q[1], gouraud, tme, abe, fge);
        g_n = 0;
        break;
    case 2:
        draw_line(c, g_q[0], g_q[1], gouraud, tme, abe, fge);
        break;
    case 3:
        draw_triangle(c, g_q[0], g_q[1], g_q[2], gouraud, tme, abe, fge);
        g_n = 0;
        break;
    case 4:
    case 5:
        draw_triangle(c, g_q[0], g_q[1], g_q[2], gouraud, tme, abe, fge);
        break;
    case 6:
        draw_sprite(c, g_q[0], g_q[1], tme, abe, fge);
        g_n = 0;
        break;
    default:
        g_n = 0;
        break;
    }
}

// The CLUT loads when TEX0 is written with a load mode, so the registers are watched here.
void draw_tex0_written(int ctx, uint64_t tex0) {
    const int psm = (tex0 >> 20) & 63;
    const int tw = (tex0 >> 26) & 15;
    // MTBA writes the first three mip descriptors on a TEX0 write.
    // The GS uses the base texture width for both axes of the allocation.
    const int storage_bits =
        (psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH) ? 32 : gs_psm_bits(psm);
    if ((REG(ctx ? R_TEX1_2 : R_TEX1_1) & (1 << 9)) && (psm & 0x30) != 0x30 && tw >= 5 &&
        tw <= (storage_bits == 32 ? 9 : 10)) {
        const uint32_t width = 1u << tw;
        uint32_t bp = tex0 & 0x3FFF, bw = std::max(1u, width >> 6);
        uint32_t blocks = width * width * storage_bits / (8 * 256);
        uint64_t mip = 0;
        for (int shift = 0; shift < 60; shift += 20) {
            bp = (bp + blocks) & 0x3FFF;
            bw = std::max(1u, bw >> 1);
            mip |= uint64_t(bp | (bw << 14)) << shift;
            blocks = std::max(1u, blocks >> 2);
        }
        gs_reg[ctx ? R_MIPTBP1_2 : R_MIPTBP1_1] = mip;
    }
    int cld = (int)(tex0 >> 61);
    if (cld == 0)
        return;
    load_clut(ctx, tex0);
}

void draw_report(FILE *f) {
    std::fprintf(f,
                 "draw: prims by type point %llu line %llu strip %llu tri %llu tristrip %llu fan "
                 "%llu sprite %llu, pixels %llu, texture samples %llu, blended %llu, alpha test "
                 "fails %llu, depth fails %llu, frames captured %llu\n",
                 (unsigned long long)g_kinds[0], (unsigned long long)g_kinds[1],
                 (unsigned long long)g_kinds[2], (unsigned long long)g_kinds[3],
                 (unsigned long long)g_kinds[4], (unsigned long long)g_kinds[5],
                 (unsigned long long)g_kinds[6], (unsigned long long)gs_pixels_drawn,
                 (unsigned long long)g_texture_samples, (unsigned long long)g_blended,
                 (unsigned long long)g_atest_fail, (unsigned long long)g_ztest_fail,
                 (unsigned long long)dfs::renderer::captured());
}

inline void read_display_row(uint32_t *row, int psm, uint32_t fbp, uint32_t fbw, int dbx, int sy,
                             int w) {
    if (psm == PSMCT32 || psm == PSMCT24) {
        const uint32_t page_row = (sy >> 5) * fbw;
        const uint8_t *blk_row = kGsBt32[(sy & 31) >> 3];
        const uint32_t col_base = ((sy & 7) >> 1) << 4;
        const int ybit = sy & 1;
        for (int x = 0; x < w; ++x) {
            const int sx = dbx + x;
            const uint32_t blk = blk_row[(sx & 63) >> 3] + fbp + ((page_row + (sx >> 6)) << 5);
            const uint32_t word = ((blk << 6) + col_base + gs_w32(sx & 7, ybit)) & 0xFFFFFu;
            row[x] = 0xFF000000u | (gs_vram[word] & 0xFFFFFFu);
        }
    } else if (psm == PSMCT16 || psm == PSMCT16S) {
        int x = 0;
        // A 16-pixel block shares eight words. Gather pairs from one row,
        // then expand the low and high halfwords into their respective pixels.
        for (; !(dbx & 15) && x + 16 <= w; x += 16) {
            const auto *base = gs_vram + gs_locate(psm, fbp, fbw, dbx + x, sy).word;
            for (int i : {0, 4}) {
                const auto *p = base + i * 2;
                const auto words =
                    _mm_unpacklo_epi64(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p)),
                                       _mm_loadl_epi64(reinterpret_cast<const __m128i *>(p + 4)));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(row + x + i), expand_rgb555(words));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(row + x + i + 8),
                                 expand_rgb555(_mm_srli_epi32(words, 16)));
            }
        }
        for (; x < w; ++x)
            row[x] = 0xff000000u | to_rgba(psm, gs_px_read(psm, fbp, fbw, dbx + x, sy));
    } else {
        for (int x = 0; x < w; ++x) {
            uint32_t c = to_rgba(psm, gs_px_read(psm, fbp, fbw, dbx + x, sy));
            row[x] = 0xFF000000u | (c & 0xFFFFFFu);
        }
    }
}

// The displayed frame as RGBA bytes. Returns false when no display circuit is on.
bool gs_display_rgba(std::vector<uint32_t> &px, int &w, int &h) {
    bool en1 = gs_pmode & 1, en2 = (gs_pmode >> 1) & 1;
    int ci = en2 ? 1 : (en1 ? 0 : -1);
    if (ci < 0)
        return false;
    uint64_t fb = gs_dispfb[ci], dp = gs_display[ci];
    uint32_t fbp = (uint32_t)(fb & 0x1FF) * 32, fbw = (uint32_t)((fb >> 9) & 63);
    int psm = (int)((fb >> 15) & 31);
    int dbx = (int)((fb >> 32) & 0x7FF), dby = (int)((fb >> 43) & 0x7FF);
    int magh = (int)((dp >> 23) & 15), magv = (int)((dp >> 27) & 3), dw = (int)((dp >> 32) & 0xFFF),
        dh = (int)((dp >> 44) & 0x7FF);
    w = (dw + 1) / (magh + 1);
    h = (dh + 1) / (magv + 1);
    if (w <= 0 || h <= 0 || w > kGsCoordSpan || h > kGsCoordSpan || !fbw)
        return false;
    // A game that draws one field of half the height into two buffers in turn (the scissor is half
    // the frame and the frame is interlaced) is shown as a progressive frame using each buffer's
    // XYOFFSET half-pixel parity and motion-adaptive deinterlacing (full-resolution weave on static
    // pixels, vertical bob on moving pixels).
    static std::vector<uint32_t> field_buf[2], prev_same[2];
    static uint64_t field_stamp[2] = {0, 0};
    static uint64_t present_seq = 0;
    static int fw = 0, fh_saved = 0;
    static uint32_t minfbp = 0xFFFFFFFFu;
    int sch =
        std::max((int)((REG(R_SCISSOR_1) >> 48) & 0x7FF), (int)((REG(R_SCISSOR_2) >> 48) & 0x7FF)) +
        1;
    bool fields = (gs_smode2 & 1) && sch * 2 <= h + 2 && sch >= 64;
    if (fields) {
        const int fh = h / 2;
        if (fw != w || fh_saved != fh) {
            field_buf[0].clear();
            field_buf[1].clear();
            prev_same[0].clear();
            prev_same[1].clear();
            field_stamp[0] = field_stamp[1] = 0;
            fw = w;
            fh_saved = fh;
        }
        ++present_seq;
        const int recorded = g_fbp_field_init ? g_fbp_field[(fbp >> 5) & 0x1FFu] : -1;
        int parity;
        if (recorded >= 0) {
            parity = recorded;
        } else {
            if (fbp < minfbp)
                minfbp = fbp;
            parity = fbp == minfbp ? 0 : 1;
        }
        const bool had_same = field_stamp[parity] != 0;
        prev_same[parity].swap(field_buf[parity]);
        auto &cur = field_buf[parity];
        cur.resize((size_t)w * fh);
        for (int y = 0; y < fh; ++y)
            read_display_row(cur.data() + (size_t)y * w, psm, fbp, fbw, dbx, dby + y, w);
        field_stamp[parity] = present_seq;

        px.resize((size_t)w * h);
        const int other = 1 - parity;
        const bool have_other = field_stamp[other] != 0 && (present_seq - field_stamp[other]) <= 3;
        const auto &prev = field_buf[other];
        const auto &same_old = prev_same[parity];
        const auto &other_old = prev_same[other];
        const bool have_other_old = other_old.size() == cur.size();
        auto avg_px = [](uint32_t a, uint32_t b) -> uint32_t {
            const uint32_t r = ((a & 0xFFu) + (b & 0xFFu) + 1u) >> 1;
            const uint32_t g = (((a >> 8) & 0xFFu) + ((b >> 8) & 0xFFu) + 1u) >> 1;
            const uint32_t bl = (((a >> 16) & 0xFFu) + ((b >> 16) & 0xFFu) + 1u) >> 1;
            return 0xFF000000u | r | (g << 8) | (bl << 16);
        };
        auto px_diff = [](uint32_t a, uint32_t b) -> int {
            const int dr = std::abs(int(a & 0xFFu) - int(b & 0xFFu));
            const int dg = std::abs(int((a >> 8) & 0xFFu) - int((b >> 8) & 0xFFu));
            const int db = std::abs(int((a >> 16) & 0xFFu) - int((b >> 16) & 0xFFu));
            return std::max({dr, dg, db});
        };
        for (int y = 0; y < fh; ++y) {
            const uint32_t *cur_row = cur.data() + (size_t)y * w;
            std::memcpy(px.data() + (size_t)(2 * y + parity) * w, cur_row,
                        (size_t)w * sizeof(uint32_t));
            uint32_t *dst_other = px.data() + (size_t)(2 * y + other) * w;
            if (!have_other) {
                const int y_up = (other == 0) ? std::max(0, y - 1) : y;
                const int y_dn = (other == 0) ? y : std::min(fh - 1, y + 1);
                const uint32_t *up_row = cur.data() + (size_t)y_up * w;
                const uint32_t *dn_row = cur.data() + (size_t)y_dn * w;
                for (int x = 0; x < w; ++x)
                    dst_other[x] = avg_px(up_row[x], dn_row[x]);
            } else if (recorded < 0) {
                std::memcpy(dst_other, prev.data() + (size_t)y * w, (size_t)w * sizeof(uint32_t));
            } else {
                const int y_up = (other == 0) ? std::max(0, y - 1) : y;
                const int y_dn = (other == 0) ? y : std::min(fh - 1, y + 1);
                const uint32_t *up_row = cur.data() + (size_t)y_up * w;
                const uint32_t *dn_row = cur.data() + (size_t)y_dn * w;
                const uint32_t *old_row = prev.data() + (size_t)y * w;
                if (had_same && same_old.size() == cur.size()) {
                    const uint32_t *prev_up = same_old.data() + (size_t)y_up * w;
                    const uint32_t *prev_dn = same_old.data() + (size_t)y_dn * w;
                    const uint32_t *prev_old_row =
                        have_other_old ? (other_old.data() + (size_t)y * w) : nullptr;
                    int x = 0;
                    // Scan four opaque pixels at once. Any RGB channel over the threshold
                    // selects the rounded vertical average for that whole pixel.
                    for (; x + 4 <= w; x += 4) {
                        auto load = [x](const uint32_t *p) {
                            return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + x));
                        };
                        auto diff = [](__m128i a, __m128i b) {
                            return _mm_sub_epi8(_mm_max_epu8(a, b), _mm_min_epu8(a, b));
                        };
                        const auto up = load(up_row), dn = load(dn_row), old = load(old_row);
                        auto motion =
                            _mm_max_epu8(diff(up, load(prev_up)), diff(dn, load(prev_dn)));
                        if (prev_old_row)
                            motion = _mm_max_epu8(motion, diff(old, load(prev_old_row)));
                        const auto excess = _mm_subs_epu8(motion, _mm_set1_epi8(16));
                        const auto still = _mm_cmpeq_epi32(excess, _mm_setzero_si128());
                        const auto result = _mm_blendv_epi8(_mm_avg_epu8(up, dn), old, still);
                        _mm_storeu_si128(reinterpret_cast<__m128i *>(dst_other + x), result);
                    }
                    for (; x < w; ++x) {
                        int motion = std::max(px_diff(up_row[x], prev_up[x]),
                                              px_diff(dn_row[x], prev_dn[x]));
                        if (prev_old_row)
                            motion = std::max(motion, px_diff(old_row[x], prev_old_row[x]));
                        dst_other[x] = (motion > 16) ? avg_px(up_row[x], dn_row[x]) : old_row[x];
                    }
                } else {
                    for (int x = 0; x < w; ++x) {
                        const uint32_t up = up_row[x], dn = dn_row[x], old = old_row[x];
                        bool comb = false;
                        for (int sh = 0; sh < 24; sh += 8) {
                            const int u = int((up >> sh) & 0xFFu);
                            const int d = int((dn >> sh) & 0xFFu);
                            const int o = int((old >> sh) & 0xFFu);
                            if (o < std::min(u, d) - 24 || o > std::max(u, d) + 24) {
                                comb = true;
                                break;
                            }
                        }
                        dst_other[x] = comb ? avg_px(up, dn) : old;
                    }
                }
            }
        }
        return true;
    }
    px.resize((size_t)w * h);
    for (int y = 0; y < h; ++y)
        read_display_row(px.data() + (size_t)y * w, psm, fbp, fbw, dbx, dby + y, w);
    return true;
}

void draw_frame_present() {
    static uint64_t n;
    ++n;
    static bool dl = std::getenv("TS_DISPLOG") != nullptr;
    if (dl && n % 100 == 0)
        std::fprintf(stderr,
                     "disp %llu: pmode %llx smode2 %llx dispfb1 %llx display1 %llx dispfb2 %llx "
                     "display2 %llx frame1 %llx scissor1 %llx prim %llx\n",
                     (unsigned long long)n, (unsigned long long)gs_pmode,
                     (unsigned long long)gs_smode2, (unsigned long long)gs_dispfb[0],
                     (unsigned long long)gs_display[0], (unsigned long long)gs_dispfb[1],
                     (unsigned long long)gs_display[1], (unsigned long long)REG(R_FRAME_1),
                     (unsigned long long)REG(R_SCISSOR_1), (unsigned long long)REG(R_PRIM));
    static std::vector<uint32_t> pixels;
    int w, h;
    auto &telemetry = dfs::sys::telemetry_counters();
    const uint64_t readout_start = telemetry.on ? dfs::sys::monotonic_ns() : 0;
    const bool shown = gs_display_rgba(pixels, w, h);
    if (readout_start)
        telemetry.readout_ns += dfs::sys::monotonic_ns() - readout_start;
    if (shown)
        dfs::renderer::submit(n, {pixels, {w, h}});
}
