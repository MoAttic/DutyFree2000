// SPDX-License-Identifier: GPL-3.0-or-later
// The drawing backend of the GS, stage B. A software rasteriser behind the register file of gs.cpp. It draws into
// the local memory itself, through the page, block and column layout, so that image moves, the display read and
// the read back of the program see what it drew. Points, lines, strips, triangles, fans and sprites, with
// gouraud shading, perspective correct texture, the CLUT formats, alpha test, depth test, alpha blending, fog,
// scissor and the frame mask.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include "gs/gs_state.h"
#include "renderer/r_public.h"
#include "shim.h"

uint64_t gs_pixels_drawn;
static uint64_t g_texture_samples, g_kinds[8], g_blended, g_atest_fail, g_ztest_fail;

namespace {
struct Vtx {
    float x, y;        // in pixels, offset removed
    uint32_t z;
    float r, g, b, a;
    float s, t, q;     // ST and Q, or U and V in texels with q = 1
    float f;
    bool uv;
};
Vtx g_q[3];
int g_n = 0;
uint32_t g_clut[2][256];   // per context, as RGBA8888 with R in the low byte, A in the high byte
bool g_clut_valid[2];
// Last XYOFFSET vertical half-pixel parity rendered into each 512-page framebuffer slot (-1 = unknown).
int8_t g_fbp_field[512];
bool g_fbp_field_init = false;

inline uint64_t REG(int r) { return gs_reg[r]; }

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
inline Ctx context() {
    Ctx x;
    x.prim = REG(R_PRIM);
    x.c = (x.prim >> 9) & 1;
    x.tex0 = REG(x.c ? R_TEX0_2 : R_TEX0_1); x.tex1 = REG(x.c ? R_TEX1_2 : R_TEX1_1); x.clamp = REG(x.c ? R_CLAMP_2 : R_CLAMP_1);
    x.xyoffset = REG(x.c ? R_XYOFFSET_2 : R_XYOFFSET_1); x.scissor = REG(x.c ? R_SCISSOR_2 : R_SCISSOR_1);
    x.alpha = REG(x.c ? R_ALPHA_2 : R_ALPHA_1); x.test = REG(x.c ? R_TEST_2 : R_TEST_1);
    x.frame = REG(x.c ? R_FRAME_2 : R_FRAME_1); x.zbuf = REG(x.c ? R_ZBUF_2 : R_ZBUF_1); x.fba = REG(x.c ? R_FBA_2 : R_FBA_1);
    return x;
}

inline uint32_t expand5(uint32_t v) { return (v << 3) | (v >> 2); }
// A pixel of a memory format as RGBA, R in the low byte
inline uint32_t to_rgba(int psm, uint32_t v) {
    switch (psm) {
        case PSMCT32: return v;
        case PSMCT24: return (v & 0xFFFFFF) | 0x80000000u;
        case PSMCT16: case PSMCT16S: return expand5(v & 31) | expand5((v >> 5) & 31) << 8 | expand5((v >> 10) & 31) << 16 | ((v >> 15) & 1 ? 0x80000000u : 0);
    }
    return v;
}
inline uint32_t from_rgba(int psm, uint32_t c) {
    switch (psm) {
        case PSMCT32: return c;
        case PSMCT24: return c & 0xFFFFFF;
        case PSMCT16: case PSMCT16S: return ((c & 0xFF) >> 3) | (((c >> 8) & 0xFF) >> 3) << 5 | (((c >> 16) & 0xFF) >> 3) << 10 | ((c >> 31) & 1) << 15;
    }
    return c;
}

// ---- the CLUT ----
void load_clut(int c, uint64_t tex0) {
    int psm = (tex0 >> 20) & 63;
    const int bits = gs_psm_bits(psm);
    if (bits > 8) return;
    const uint32_t cbp = (tex0 >> 37) & 0x3FFF;
    const int cpsm = (tex0 >> 51) & 15;
    const bool csm2 = (tex0 >> 55) & 1;
    const int n = 1 << bits;
    const bool clut16 = cpsm == PSMCT16 || cpsm == PSMCT16S;
    const int cp = clut16 || cpsm == PSMCT24 ? cpsm : PSMCT32;
    const uint64_t texclut = REG(R_TEXCLUT);
    const int cbw = texclut & 63, cou = ((texclut >> 6) & 63) * 16, cov = (texclut >> 12) & 1023;
    for (int i = 0; i < n; ++i) {
        uint32_t v;
        if (csm2) {
            v = gs_px_read(cp, cbp, cbw, cou + i, cov);
        } else if (n == 16 || clut16) {
            // CSM1 four-bit palettes occupy two rows of eight source texels.
            // A 16-bit CLUT fits two such groups across each pair of rows.
            const int x = (i & 7) + ((i & 16) >> 1);
            const int y = ((i & 8) >> 3) + ((i >> 5) * 2);
            v = gs_px_read(cp, cbp, 1, x, y);
        } else {
            const int csa = (tex0 >> 56) & 15;
            const int entry = std::min((i >> 4) + csa, 15) * 16 + (i & 15);
            const int j = (entry & 0xE7) | ((entry & 0x10) >> 1) | ((entry & 8) << 1);
            v = gs_px_read(cp, cbp, 1, j & 15, j >> 4);
        }
        g_clut[c][i] = to_rgba(cp, v);
    }
    g_clut_valid[c] = true;
}

// ---- texture fetch ----
struct TexLevel {
    uint32_t tbp, tbw;
    int w, h;
    int minu, maxu, minv, maxv;
};

struct Tex {
    TexLevel levels[7];
    int psm, cps, wms, wmt, tfx;
    const uint32_t *palette;
    bool tcc, mag_linear, fixed_lod, single_filter;
    int min_filter, max_level, lod_scale;
    float lod_bias;
    uint32_t ta0, ta1;
    bool aem;
};
inline int wrap1(int v, int mode, int size, int minv, int maxv) {
    switch (mode) {
        case 0: return v & (size - 1);
        case 1: return v < 0 ? 0 : (v > size - 1 ? size - 1 : v);
        case 2: return v < minv ? minv : (v > maxv ? maxv : v);
        default: return (v & minv) | maxv;
    }
}
inline uint32_t texel(const Tex &t, const TexLevel &level, int u, int v) {
    u = wrap1(u, t.wms, level.w, level.minu, level.maxu);
    v = wrap1(v, t.wmt, level.h, level.minv, level.maxv);
    uint32_t px = gs_px_read(t.psm, level.tbp, level.tbw, u, v);
    ++g_texture_samples;
    uint32_t c = t.palette ? t.palette[px] : to_rgba(t.psm, px);
    // alpha of the formats that carry less than 8 bits of it
    int cps = t.cps;
    if (cps == PSMCT24 || cps == PSMCT16 || cps == PSMCT16S) {
        uint32_t a8;
        if (cps == PSMCT24) a8 = t.ta0;
        else a8 = (c >> 31) ? t.ta1 : t.ta0;
        if (t.aem && (cps == PSMCT24 ? (c & 0xFFFFFF) == 0 : c == 0)) a8 = 0;
        c = (c & 0xFFFFFF) | a8 << 24;
    }
    return c;
}
inline void sample_level(const Tex &t, int index, bool linear, float u, float v,
                         float &r, float &g, float &b, float &a) {
    const TexLevel &level = t.levels[index];
    const float scale = 1.0f / (1 << index);
    u *= scale;
    v *= scale;
    if (!linear) {
        uint32_t c = texel(t, level, (int)std::floor(u), (int)std::floor(v));
        r = c & 255; g = (c >> 8) & 255; b = (c >> 16) & 255; a = c >> 24;
        return;
    }
    float uu = u - 0.5f, vv = v - 0.5f;
    int u0 = (int)std::floor(uu), v0 = (int)std::floor(vv);
    float fu = uu - u0, fv = vv - v0;
    uint32_t c00 = texel(t, level, u0, v0), c10 = texel(t, level, u0 + 1, v0), c01 = texel(t, level, u0, v0 + 1), c11 = texel(t, level, u0 + 1, v0 + 1);
    float w00 = (1 - fu) * (1 - fv), w10 = fu * (1 - fv), w01 = (1 - fu) * fv, w11 = fu * fv;
    auto ch = [&](int sh) { return w00 * ((c00 >> sh) & 255) + w10 * ((c10 >> sh) & 255) + w01 * ((c01 >> sh) & 255) + w11 * ((c11 >> sh) & 255); };
    r = ch(0); g = ch(8); b = ch(16); a = ch(24);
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
    if (t.single_filter || uv || t.fixed_lod || !std::isfinite(q)) return t.lod_bias;
    if (q == 0) return std::numeric_limits<float>::infinity();
    return t.lod_bias - t.lod_scale * fast_log2_abs(q);
}

inline void sample(const Tex &t, float u, float v, float lod,
                   float &r, float &g, float &b, float &a) {
    if (!std::isfinite(u) || !std::isfinite(v)) { r = g = b = a = 0; return; }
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
    bool ate, zte; int atst, aref, afail, ztst; bool date, datm;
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
        case 0: return false; case 1: return true; case 2: return a < ref; case 3: return a <= ref;
        case 4: return a == ref; case 5: return a >= ref; case 6: return a > ref; default: return a != ref;
    }
}

inline void put_pixel(const Target &T, int x, int y, uint32_t z, float r, float g, float b, float a, float f,
                      float u, float v, float lod) {
    // texture
    float tr = r, tg = g, tb = b, ta = a;
    if (T.tme) {
        float cr, cg, cb, ca;
        sample(T.tex, u, v, lod, cr, cg, cb, ca);
        if (!T.tex.tcc) ca = a;
        switch (T.tex.tfx) {
            case 0: tr = cr * r / 128.0f; tg = cg * g / 128.0f; tb = cb * b / 128.0f; ta = T.tex.tcc ? ca * a / 128.0f : a; break;
            case 1: tr = cr; tg = cg; tb = cb; ta = T.tex.tcc ? ca : a; break;
            case 2: tr = cr * r / 128.0f + a; tg = cg * g / 128.0f + a; tb = cb * b / 128.0f + a; ta = T.tex.tcc ? ca + a : a; break;
            default: tr = cr * r / 128.0f + a; tg = cg * g / 128.0f + a; tb = cb * b / 128.0f + a; ta = T.tex.tcc ? ca : a; break;
        }
        auto cl = [](float v) { return v < 0 ? 0.0f : (v > 255 ? 255.0f : v); };
        tr = cl(tr); tg = cl(tg); tb = cl(tb); ta = cl(ta);
    }
    if (T.fge) {
        float ff = f / 255.0f;
        tr = ff * tr + (1 - ff) * (T.fogcol & 255); tg = ff * tg + (1 - ff) * ((T.fogcol >> 8) & 255); tb = ff * tb + (1 - ff) * ((T.fogcol >> 16) & 255);
    }
    int ia = (int)ta;
    // alpha test
    const uint32_t alpha = static_cast<uint32_t>(ia) & 255;
    const bool blend = T.abe && (!T.pabe || (alpha & 128));
    bool fb_write = true, z_write = true, rgb_only = false;
    if (T.ate) {
        if (!atest(T.atst, alpha, T.aref)) {
            ++g_atest_fail;
            switch (T.afail) { case 0: return; case 1: z_write = false; break; case 2: fb_write = false; break; default: rgb_only = true; z_write = false; break; }
        }
    }
    // destination alpha test
    const bool read_dst = T.date || (fb_write && (blend || T.fbmask || rgb_only));
    uint32_t dpx = read_dst ? gs_px_read(T.fpsm, T.fbp, T.fbw, x, y) : 0;
    uint32_t dst = (T.date || blend) ? to_rgba(T.fpsm, dpx) : 0;
    if (T.date) {
        int da = T.fpsm == PSMCT32 ? (dst >> 31) : (T.fpsm == PSMCT16 || T.fpsm == PSMCT16S ? (dst >> 31) : 1);
        if (da != (int)T.datm) return;
    }
    // depth test
    z = std::min(z, T.zmax);
    if (T.zte && T.ztst != 1) {
        if (T.ztst == 0) { ++g_ztest_fail; return; }
        const uint32_t zold = gs_px_read(T.zpsm, T.zbp, T.fbw, x, y);
        if (z < zold || (T.ztst == 3 && z == zold)) { ++g_ztest_fail; return; }
    }
    // blend
    if (blend && fb_write) {
        float sc[3] = {tr, tg, tb}, dc[3] = {(float)(dst & 255), (float)((dst >> 8) & 255), (float)((dst >> 16) & 255)};
        float asrc = (float)(ia & 255), adst = T.fpsm == PSMCT32 ? (float)(dst >> 24) : 128.0f;
        float cf = T.ab_c == 0 ? asrc : (T.ab_c == 1 ? adst : (float)T.fix);
        float out[3];
        for (int k = 0; k < 3; ++k) {
            float A = T.ab_a == 0 ? sc[k] : (T.ab_a == 1 ? dc[k] : 0), B = T.ab_b == 0 ? sc[k] : (T.ab_b == 1 ? dc[k] : 0), D = T.ab_d == 0 ? sc[k] : (T.ab_d == 1 ? dc[k] : 0);
            out[k] = (A - B) * cf / 128.0f + D;
        }
        tr = out[0]; tg = out[1]; tb = out[2];
        ++g_blended;
    }
    if (fb_write) {
        const int d = T.dither ? T.dither_matrix[y & 3][x & 3] : 0;
        auto channel = [&](float value) -> uint32_t {
            int component = static_cast<int>(value) + d;
            return T.colclamp ? std::clamp(component, 0, 255) : (component & 255);
        };
        uint32_t src = channel(tr) | channel(tg) << 8 | channel(tb) << 16 | alpha << 24;
        if (T.fba) src |= 0x80000000u;
        uint32_t px = from_rgba(T.fpsm, src);
        const uint32_t mask = T.fbmask | (rgb_only ? T.alpha_mask : 0);
        px = (px & ~mask) | (dpx & mask);
        gs_px_write(T.fpsm, T.fbp, T.fbw, x, y, px);
        ++gs_pixels_drawn;
    }
    if (z_write && !T.zmsk) gs_px_write(T.zpsm, T.zbp, T.fbw, x, y, z);
}

inline bool in_scissor(const Target &T, int x, int y) {
    return x >= T.sx0 && x <= T.sx1 && y >= T.sy0 && y <= T.sy1;
}

inline float inverse_q(float q) { return q != 0 ? 1.0f / q : 0; }

inline void put_vertex_pixel(const Target &T, int x, int y, uint32_t z, float r, float g, float b, float a,
                             float f, float s, float t, float q, bool uv) {
    if (T.tme && !uv) {
        const float iq = inverse_q(q);
        s = s * iq * T.tex.levels[0].w;
        t = t * iq * T.tex.levels[0].h;
    }
    put_pixel(T, x, y, z, r, g, b, a, f, s, t, T.tme ? texture_lod(T.tex, q, uv) : 0);
}

Target make_target(const Ctx &c, bool tme, bool abe, bool fge) {
    Target T{};
    T.fpsm = (c.frame >> 24) & 63; if (T.fpsm == 0x1B) T.fpsm = PSMCT32;
    T.fbp = (uint32_t)(c.frame & 0x1FF) * 32; T.fbw = (uint32_t)((c.frame >> 16) & 63); if (!T.fbw) T.fbw = 1;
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
    T.zpsm = (int)(((c.zbuf >> 24) & 15) | 0x30); T.zbp = (uint32_t)(c.zbuf & 0x1FF) * 32; T.zmsk = (c.zbuf >> 32) & 1;
    T.zmax = T.zpsm == PSMZ16 || T.zpsm == PSMZ16S ? 0xFFFF :
             T.zpsm == PSMZ24 ? 0xFFFFFF : 0xFFFFFFFFu;
    T.sx0 = (int)(c.scissor & 0x7FF); T.sx1 = (int)((c.scissor >> 16) & 0x7FF); T.sy0 = (int)((c.scissor >> 32) & 0x7FF); T.sy1 = (int)((c.scissor >> 48) & 0x7FF);
    T.ate = c.test & 1; T.atst = (c.test >> 1) & 7; T.aref = (c.test >> 4) & 255; T.afail = (c.test >> 12) & 3;
    T.date = (c.test >> 14) & 1; T.datm = (c.test >> 15) & 1; T.zte = (c.test >> 16) & 1; T.ztst = (c.test >> 17) & 3;
    T.abe = abe; T.pabe = REG(R_PABE) & 1; T.fge = fge; T.tme = tme; T.colclamp = REG(R_COLCLAMP) & 1;
    T.ab_a = c.alpha & 3; T.ab_b = (c.alpha >> 2) & 3; T.ab_c = (c.alpha >> 4) & 3; T.ab_d = (c.alpha >> 6) & 3; T.fix = (int)((c.alpha >> 32) & 255);
    T.fogcol = (uint32_t)REG(R_FOGCOL) & 0xFFFFFF;
    T.fba = c.fba & 1;
    if (tme) {
        Tex &t = T.tex;
        t.psm = (c.tex0 >> 20) & 63;
        t.palette = gs_psm_bits(t.psm) <= 8 ? g_clut[c.c] : nullptr;
        t.cps = t.palette ? (c.tex0 >> 51) & 15 : t.psm;
        t.tcc = (c.tex0 >> 34) & 1;
        t.tfx = (c.tex0 >> 35) & 3;
        t.wms = c.clamp & 3;
        t.wmt = (c.clamp >> 2) & 3;
        t.mag_linear = (c.tex1 >> 5) & 1;
        t.min_filter = (c.tex1 >> 6) & 7;
        t.fixed_lod = c.tex1 & 1;
        t.max_level = std::min<int>((c.tex1 >> 2) & 7, 6);
        t.single_filter = (t.min_filter < 2 || t.max_level == 0) &&
                          t.mag_linear == (t.min_filter == 1 || (t.min_filter >= 4 && t.min_filter <= 5));
        t.lod_scale = 1 << ((c.tex1 >> 19) & 3);
        t.lod_bias = (static_cast<int>(((c.tex1 >> 32) & 0xFFF) ^ 0x800) - 0x800) / 16.0f;
        const uint64_t ta = REG(R_TEXA);
        t.ta0 = ta & 255; t.aem = (ta >> 15) & 1; t.ta1 = (ta >> 32) & 255;
        const int tw = (c.tex0 >> 26) & 15, th = (c.tex0 >> 30) & 15;
        const uint64_t mip1 = REG(c.c ? R_MIPTBP1_2 : R_MIPTBP1_1);
        const uint64_t mip2 = REG(c.c ? R_MIPTBP2_2 : R_MIPTBP2_1);
        for (int i = 0; i <= t.max_level; ++i) {
            uint64_t bp = i == 0 ? c.tex0 : (i <= 3 ? mip1 : mip2) >> (((i - 1) % 3) * 20);
            TexLevel &level = t.levels[i];
            level.tbp = bp & 0x3FFF;
            level.tbw = std::max<uint32_t>((bp >> 14) & 63, 1);
            level.w = 1 << std::max(0, tw - i);
            level.h = 1 << std::max(0, th - i);
            level.minu = ((c.clamp >> 4) & 0x3FF) >> i;
            level.maxu = ((c.clamp >> 14) & 0x3FF) >> i;
            level.minv = ((c.clamp >> 24) & 0x3FF) >> i;
            level.maxv = ((c.clamp >> 34) & 0x3FF) >> i;
        }
    }
    return T;
}

// ---- triangles ----
inline double edge(double ax, double ay, double bx, double by, double px, double py) { return (bx - ax) * (py - ay) - (by - ay) * (px - ax); }

// Clip a scanline to one edge. An exclusive edge needs at least one unit
// of area in the GS's 1/16-pixel coordinate grid.
bool clip_edge(double value, double step, bool inclusive, int &first, int &last) {
    const double limit = inclusive ? 0 : 1.0 / 256;
    if (step > 0) first = std::max(first, (int)std::ceil((limit - value) / step));
    else if (step < 0) last = std::min(last, (int)std::floor((limit - value) / step));
    else if (value < limit) return false;
    return first <= last;
}

void draw_triangle(const Ctx &c, const Vtx &v0, const Vtx &v1, const Vtx &v2, bool gouraud, bool tme, bool abe, bool fge) {
    Target T = make_target(c, tme, abe, fge);
    double area = edge(v0.x, v0.y, v1.x, v1.y, v2.x, v2.y);
    if (area == 0) return;
    double minx = std::min({v0.x, v1.x, v2.x}), maxx = std::max({v0.x, v1.x, v2.x});
    double miny = std::min({v0.y, v1.y, v2.y}), maxy = std::max({v0.y, v1.y, v2.y});
    int x0 = std::max((int)std::ceil(minx - 0.5), T.sx0), x1 = std::min((int)std::floor(maxx - 0.5), T.sx1);
    int y0 = std::max((int)std::ceil(miny - 0.5), T.sy0), y1 = std::min((int)std::floor(maxy - 0.5), T.sy1);
    if (x1 < x0 || y1 < y0) return;
    const Vtx *flat = &v2;
    // the sign of the area gives the winding. Edge tests use the same sign.
    double sgn = area > 0 ? 1.0 : -1.0;
    auto topleft = [&](double ax, double ay, double bx, double by) {
        double dx = (bx - ax) * sgn, dy = (by - ay) * sgn;
        return (dy < 0) || (dy == 0 && dx > 0);   // bias for the pixels exactly on the edge
    };
    bool tl0 = topleft(v1.x, v1.y, v2.x, v2.y), tl1 = topleft(v2.x, v2.y, v0.x, v0.y), tl2 = topleft(v0.x, v0.y, v1.x, v1.y);
    const double sx0 = (v1.y - v2.y) * sgn, sx1 = (v2.y - v0.y) * sgn, sx2 = (v0.y - v1.y) * sgn;
    const double inv_area = 1.0 / std::fabs(area);
    const float db0 = (float)(sx0 * inv_area), db1 = (float)(sx1 * inv_area), db2 = (float)(sx2 * inv_area);
    const float dr = gouraud ? (db0 * v0.r + db1 * v1.r + db2 * v2.r) : 0.0f;
    const float dg = gouraud ? (db0 * v0.g + db1 * v1.g + db2 * v2.g) : 0.0f;
    const float db = gouraud ? (db0 * v0.b + db1 * v1.b + db2 * v2.b) : 0.0f;
    const float da = gouraud ? (db0 * v0.a + db1 * v1.a + db2 * v2.a) : 0.0f;
    const double dz = sx0 * inv_area * (double)v0.z + sx1 * inv_area * (double)v1.z + sx2 * inv_area * (double)v2.z;
    const float ds = tme ? (db0 * v0.s + db1 * v1.s + db2 * v2.s) : 0.0f;
    const float dt = tme ? (db0 * v0.t + db1 * v1.t + db2 * v2.t) : 0.0f;
    const float dq = (tme && !v2.uv) ? (db0 * v0.q + db1 * v1.q + db2 * v2.q) : 0.0f;
    const float df = fge ? (db0 * v0.f + db1 * v1.f + db2 * v2.f) : 0.0f;
    for (int y = y0; y <= y1; ++y) {
        const double px = x0 + 0.5, py = y + 0.5;
        double w0 = edge(v1.x, v1.y, v2.x, v2.y, px, py) * sgn;
        double w1 = edge(v2.x, v2.y, v0.x, v0.y, px, py) * sgn;
        double w2 = edge(v0.x, v0.y, v1.x, v1.y, px, py) * sgn;
        int first = 0, last = x1 - x0;
        if (!clip_edge(w0, sx0, tl0, first, last) ||
            !clip_edge(w1, sx1, tl1, first, last) ||
            !clip_edge(w2, sx2, tl2, first, last)) continue;
        w0 += first * sx0;
        w1 += first * sx1;
        w2 += first * sx2;
        const float b0 = (float)(w0 * inv_area), b1 = (float)(w1 * inv_area), b2 = (float)(w2 * inv_area);
        float r = gouraud ? (b0 * v0.r + b1 * v1.r + b2 * v2.r) : flat->r;
        float g = gouraud ? (b0 * v0.g + b1 * v1.g + b2 * v2.g) : flat->g;
        float b = gouraud ? (b0 * v0.b + b1 * v1.b + b2 * v2.b) : flat->b;
        float a = gouraud ? (b0 * v0.a + b1 * v1.a + b2 * v2.a) : flat->a;
        double zf = (w0 * inv_area) * (double)v0.z + (w1 * inv_area) * (double)v1.z + (w2 * inv_area) * (double)v2.z;
        float s = tme ? (b0 * v0.s + b1 * v1.s + b2 * v2.s) : 0.0f;
        float t = tme ? (b0 * v0.t + b1 * v1.t + b2 * v2.t) : 0.0f;
        float q = (tme && !v2.uv) ? (b0 * v0.q + b1 * v1.q + b2 * v2.q) : 1.0f;
        float f = fge ? (b0 * v0.f + b1 * v1.f + b2 * v2.f) : 0.0f;
        // GS coordinates are multiples of 1/16, so scanline stepping is exact.
        for (int x = x0 + first; x <= x0 + last; ++x) {
            uint32_t z = zf < 0 ? 0 : (zf > 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)zf);
            put_vertex_pixel(T, x, y, z, r, g, b, a, f, s, t, q, v2.uv);
            r += dr; g += dg; b += db; a += da;
            zf += dz;
            s += ds; t += dt; q += dq; f += df;
        }
    }
}

void draw_sprite(const Ctx &c, const Vtx &a, const Vtx &b, bool tme, bool abe, bool fge) {
    Target T = make_target(c, tme, abe, fge);
    float xl = std::min(a.x, b.x), xr = std::max(a.x, b.x), yt = std::min(a.y, b.y), yb = std::max(a.y, b.y);
    int x0 = (int)std::ceil(xl - 0.5f), x1 = (int)std::ceil(xr - 0.5f) - 1, y0 = (int)std::ceil(yt - 0.5f), y1 = (int)std::ceil(yb - 0.5f) - 1;
    x0 = std::max(x0, T.sx0); x1 = std::min(x1, T.sx1); y0 = std::max(y0, T.sy0); y1 = std::min(y1, T.sy1);
    if (x1 < x0 || y1 < y0) return;
    const float dx = b.x - a.x, dy = b.y - a.y;
    // Scissor limits X to 11 bits. Reuse the horizontal interpolation on each row.
    float columns[2048];
    const float iq = inverse_q(b.q);
    const float lod = tme ? texture_lod(T.tex, b.q, b.uv) : 0;
    if (tme) {
        for (int x = x0; x <= x1; ++x) {
            const float s = a.s + (b.s - a.s) * ((x + 0.5f - a.x) / dx);
            columns[x] = b.uv ? s : s * iq * T.tex.levels[0].w;
        }
    }
    for (int y = y0; y <= y1; ++y) {
        const float t = tme ? a.t + (b.t - a.t) * ((y + 0.5f - a.y) / dy) : 0;
        const float v = tme && !b.uv ? t * iq * T.tex.levels[0].h : t;
        for (int x = x0; x <= x1; ++x) {
            put_pixel(T, x, y, b.z, b.r, b.g, b.b, b.a, b.f, tme ? columns[x] : 0, v, lod);
        }
    }
}

void draw_line(const Ctx &c, const Vtx &a, const Vtx &b, bool gouraud, bool tme, bool abe, bool fge) {
    Target T = make_target(c, tme, abe, fge);
    float dx = b.x - a.x, dy = b.y - a.y;
    int n = (int)std::ceil(std::max(std::fabs(dx), std::fabs(dy)));
    if (n < 1) n = 1;
    for (int i = 0; i <= n; ++i) {
        float k = (float)i / n;
        int x = (int)std::floor(a.x + dx * k), y = (int)std::floor(a.y + dy * k);
        if (!in_scissor(T, x, y)) continue;
        float r = gouraud ? a.r + (b.r - a.r) * k : b.r, g = gouraud ? a.g + (b.g - a.g) * k : b.g, bl = gouraud ? a.b + (b.b - a.b) * k : b.b, al = gouraud ? a.a + (b.a - a.a) * k : b.a;
        double zf = (double)a.z + ((double)b.z - (double)a.z) * k;
        put_vertex_pixel(T, x, y, zf < 0 ? 0 : (uint32_t)zf, r, g, bl, al, a.f + (b.f - a.f) * k, a.s + (b.s - a.s) * k, a.t + (b.t - a.t) * k, a.q + (b.q - a.q) * k, b.uv);
    }
}
}  // namespace

void draw_prim_changed() { g_n = 0; }

void draw_vertex_kick(int reg, bool kick) {
    Ctx c = context();
    uint64_t xyz = REG(reg);
    Vtx v;
    int ofx = (int)(c.xyoffset & 0xFFFF), ofy = (int)((c.xyoffset >> 32) & 0xFFFF);
    v.x = ((int)(xyz & 0xFFFF) - ofx) / 16.0f; v.y = ((int)((xyz >> 16) & 0xFFFF) - ofy) / 16.0f;
    bool zf = (reg == R_XYZF2 || reg == R_XYZF3);
    v.z = zf ? (uint32_t)((xyz >> 32) & 0xFFFFFF) : (uint32_t)(xyz >> 32);
    v.f = zf ? (float)(xyz >> 56) : (float)(REG(R_FOG) >> 56);
    uint64_t rg = REG(R_RGBAQ);
    v.r = (float)(rg & 255); v.g = (float)((rg >> 8) & 255); v.b = (float)((rg >> 16) & 255); v.a = (float)((rg >> 24) & 255);
    uint32_t qb = (uint32_t)(rg >> 32); std::memcpy(&v.q, &qb, 4);
    bool fst = (c.prim >> 8) & 1;
    v.uv = fst;
    if (fst) { uint64_t uv = REG(R_UV); v.s = (float)(uv & 0x3FFF) / 16.0f; v.t = (float)((uv >> 16) & 0x3FFF) / 16.0f; v.q = 1.0f; }
    else { uint64_t st = REG(R_ST); uint32_t sb = (uint32_t)st, tb = (uint32_t)(st >> 32); std::memcpy(&v.s, &sb, 4); std::memcpy(&v.t, &tb, 4); }
    int type = (int)(c.prim & 7);
    bool gouraud = (c.prim >> 3) & 1, tme = (c.prim >> 4) & 1, fge = (c.prim >> 5) & 1, abe = (c.prim >> 6) & 1;
    // the queue
    int need = (type == 0) ? 1 : (type == 1 || type == 2 || type == 6) ? 2 : 3;
    if (g_n < need) g_q[g_n++] = v;
    else { // strips and fans shift
        if (type == 2) { g_q[0] = g_q[1]; g_q[1] = v; }
        else if (type == 4) { g_q[0] = g_q[1]; g_q[1] = g_q[2]; g_q[2] = v; }
        else if (type == 5) { g_q[1] = g_q[2]; g_q[2] = v; }
        else { g_n = 0; g_q[g_n++] = v; }
    }
    if (g_n < need || !kick) return;
    record_fbp_field(c);
    ++gs_prims_drawn; ++g_kinds[type];
    gs_prim_kinds[type & 7]++;
    if (tme && g_clut_valid[c.c] == false) load_clut(c.c, c.tex0);
    switch (type) {
        case 0: {
            const Target T = make_target(c, tme, abe, fge);
            const Vtx &point = g_q[0];
            int x = (int)std::floor(point.x), y = (int)std::floor(point.y);
            if (in_scissor(T, x, y))
                put_vertex_pixel(T, x, y, point.z, point.r, point.g, point.b, point.a,
                                 point.f, point.s, point.t, point.q, point.uv);
            g_n = 0;
            break;
        }
        case 1: draw_line(c, g_q[0], g_q[1], gouraud, tme, abe, fge); g_n = 0; break;
        case 2: draw_line(c, g_q[0], g_q[1], gouraud, tme, abe, fge); break;
        case 3: draw_triangle(c, g_q[0], g_q[1], g_q[2], gouraud, tme, abe, fge); g_n = 0; break;
        case 4: case 5: draw_triangle(c, g_q[0], g_q[1], g_q[2], gouraud, tme, abe, fge); break;
        case 6: draw_sprite(c, g_q[0], g_q[1], tme, abe, fge); g_n = 0; break;
        default: g_n = 0; break;
    }
}

// The CLUT loads when TEX0 is written with a load mode, so the registers are watched here.
void draw_tex0_written(int ctx, uint64_t tex0) {
    const int psm = (tex0 >> 20) & 63;
    const int tw = (tex0 >> 26) & 15;
    // MTBA writes the first three mip descriptors on a TEX0 write.
    // The GS uses the base texture width for both axes of the allocation.
    const int storage_bits = (psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH) ? 32 : gs_psm_bits(psm);
    if ((REG(ctx ? R_TEX1_2 : R_TEX1_1) & (1 << 9)) &&
        (psm & 0x30) != 0x30 && tw >= 5 && tw <= (storage_bits == 32 ? 9 : 10)) {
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
    if (cld == 0) return;
    load_clut(ctx, tex0);
}

void draw_report(FILE *f) {
    std::fprintf(f, "draw: prims by type point %llu line %llu strip %llu tri %llu tristrip %llu fan %llu sprite %llu, pixels %llu, texture samples %llu, blended %llu, alpha test fails %llu, depth fails %llu, frames captured %llu\n",
                 (unsigned long long)g_kinds[0], (unsigned long long)g_kinds[1], (unsigned long long)g_kinds[2], (unsigned long long)g_kinds[3], (unsigned long long)g_kinds[4],
                 (unsigned long long)g_kinds[5], (unsigned long long)g_kinds[6], (unsigned long long)gs_pixels_drawn, (unsigned long long)g_texture_samples,
                 (unsigned long long)g_blended, (unsigned long long)g_atest_fail, (unsigned long long)g_ztest_fail, (unsigned long long)dfs::renderer::captured());
}

inline void read_display_row(uint32_t *row, int psm, uint32_t fbp, uint32_t fbw, int dbx, int sy, int w) {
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
        const uint32_t page_row = (sy >> 6) * fbw;
        const uint8_t *blk_row = (psm == PSMCT16S ? kGsBt16s : kGsBt16)[(sy & 63) >> 3];
        const uint32_t col_base = ((sy & 7) >> 1) << 4;
        const int ybit = sy & 1;
        for (int x = 0; x < w; ++x) {
            const int sx = dbx + x;
            const uint32_t blk = blk_row[(sx & 63) >> 4] + fbp + ((page_row + (sx >> 6)) << 5);
            const uint32_t word = ((blk << 6) + col_base + gs_w32(sx & 7, ybit)) & 0xFFFFFu;
            const uint32_t v = (gs_vram[word] >> ((sx & 8) * 2)) & 0xFFFFu;
            row[x] = 0xFF000000u | expand5(v & 31u) | (expand5((v >> 5) & 31u) << 8) | (expand5((v >> 10) & 31u) << 16);
        }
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
    if (ci < 0) return false;
    uint64_t fb = gs_dispfb[ci], dp = gs_display[ci];
    uint32_t fbp = (uint32_t)(fb & 0x1FF) * 32, fbw = (uint32_t)((fb >> 9) & 63); int psm = (int)((fb >> 15) & 31);
    int dbx = (int)((fb >> 32) & 0x7FF), dby = (int)((fb >> 43) & 0x7FF);
    int magh = (int)((dp >> 23) & 15), magv = (int)((dp >> 27) & 3), dw = (int)((dp >> 32) & 0xFFF), dh = (int)((dp >> 44) & 0x7FF);
    w = (dw + 1) / (magh + 1); h = (dh + 1) / (magv + 1);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || !fbw) return false;
    // A game that draws one field of half the height into two buffers in turn (the scissor is half the frame and the
    // frame is interlaced) is shown as a progressive frame using each buffer's XYOFFSET half-pixel parity and
    // motion-adaptive deinterlacing (full-resolution weave on static pixels, vertical bob on moving pixels).
    static std::vector<uint32_t> field_buf[2], prev_same[2];
    static uint64_t field_stamp[2] = {0, 0};
    static uint64_t present_seq = 0;
    static int fw = 0, fh_saved = 0;
    static uint32_t minfbp = 0xFFFFFFFFu;
    int sch = std::max((int)((REG(R_SCISSOR_1) >> 48) & 0x7FF), (int)((REG(R_SCISSOR_2) >> 48) & 0x7FF)) + 1;
    bool fields = (gs_smode2 & 1) && sch * 2 <= h + 2 && sch >= 64;
    if (fields) {
        const int fh = h / 2;
        if (fw != w || fh_saved != fh) {
            field_buf[0].clear(); field_buf[1].clear();
            prev_same[0].clear(); prev_same[1].clear();
            field_stamp[0] = field_stamp[1] = 0;
            fw = w; fh_saved = fh;
        }
        ++present_seq;
        const int recorded = g_fbp_field_init ? g_fbp_field[(fbp >> 5) & 0x1FFu] : -1;
        int parity;
        if (recorded >= 0) {
            parity = recorded;
        } else {
            if (fbp < minfbp) minfbp = fbp;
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
            std::memcpy(px.data() + (size_t)(2 * y + parity) * w, cur_row, (size_t)w * sizeof(uint32_t));
            uint32_t *dst_other = px.data() + (size_t)(2 * y + other) * w;
            if (!have_other) {
                const int y_up = (other == 0) ? std::max(0, y - 1) : y;
                const int y_dn = (other == 0) ? y : std::min(fh - 1, y + 1);
                const uint32_t *up_row = cur.data() + (size_t)y_up * w;
                const uint32_t *dn_row = cur.data() + (size_t)y_dn * w;
                for (int x = 0; x < w; ++x) dst_other[x] = avg_px(up_row[x], dn_row[x]);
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
                    const uint32_t *prev_old_row = have_other_old ? (other_old.data() + (size_t)y * w) : nullptr;
                    for (int x = 0; x < w; ++x) {
                        int motion = std::max(px_diff(up_row[x], prev_up[x]), px_diff(dn_row[x], prev_dn[x]));
                        if (prev_old_row) motion = std::max(motion, px_diff(old_row[x], prev_old_row[x]));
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
                            if (o < std::min(u, d) - 24 || o > std::max(u, d) + 24) { comb = true; break; }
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
    if (dl && n % 100 == 0) std::fprintf(stderr, "disp %llu: pmode %llx smode2 %llx dispfb1 %llx display1 %llx dispfb2 %llx display2 %llx frame1 %llx scissor1 %llx prim %llx\n", (unsigned long long)n, (unsigned long long)gs_pmode, (unsigned long long)gs_smode2, (unsigned long long)gs_dispfb[0], (unsigned long long)gs_display[0], (unsigned long long)gs_dispfb[1], (unsigned long long)gs_display[1], (unsigned long long)REG(R_FRAME_1), (unsigned long long)REG(R_SCISSOR_1), (unsigned long long)REG(R_PRIM));
    static std::vector<uint32_t> pixels;
    int w, h;
    if (gs_display_rgba(pixels, w, h)) dfs::renderer::submit(n, {pixels, {w, h}});
}
