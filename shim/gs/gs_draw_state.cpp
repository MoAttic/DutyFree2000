// SPDX-License-Identifier: GPL-3.0-or-later
// The shared state of the GS drawing backend: the CLUT cache, the texel lift cache and the
// decode of the registers into the target and texture of a draw.
#include "gs/gs_draw_setup.h"
#include "renderer/r_native.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

uint64_t gs_pixels_drawn;
bool gs_lift_enabled = true;
uint64_t gs_lift_lifts, gs_lift_hits;

namespace dfs::gs_draw {
uint64_t g_texture_samples, g_kinds[8], g_blended, g_atest_fail, g_ztest_fail;
Vtx g_q[3];
int g_n = 0;
uint32_t g_clut[2][256]; // per context, as RGBA8888 with R in the low byte, A in the high byte
__m128 g_clut_f[2][256];
bool g_clut_alpha128[2];
bool g_clut_valid[2];
uint64_t g_clut_key[2];
uint64_t g_clut_gen[2];
uint64_t g_clut_hash[2]; // of the loaded entries, part of the key of a lifted indexed texture
uint32_t g_clut_cbp[2];
int8_t g_fbp_field[512];
bool g_fbp_field_init = false;

/** Loads the palette of an indexed texture from local memory into the CLUT cache of a context. The
 * load is skipped when the key and the memory generation match the cached ones. */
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

namespace {
/** One cached texture lift, decoded once from the swizzled pages by the guest decoder itself so
 * that a lifted texel is the texel the guest path returns. The key holds everything the decode
 * reads besides the pages: format, base, width, size, the alpha rules and the CLUT entries. The
 * pages are watched by their write stamps, and an entry whose pages were written is lifted again.
 * The cache has no fixed count: one entry per descriptor ever seen. */
struct LiftEntry {
    dfs::renderer::TextureHandle handle;
    uint64_t epoch, stamp, checked;
};
std::map<std::array<uint64_t, 3>, LiftEntry> g_lift;
GsPageSpan g_dirty[2]; // the pages the draw in flight writes, never lifted from
int g_dirty_n;

/** Tells whether two page spans share a page. */
inline bool spans_overlap(const GsPageSpan &a, const GsPageSpan &b) {
    if (!a.count || !b.count)
        return false;
    return ((b.first - a.first) & (kGsPages - 1)) < a.count ||
           ((a.first - b.first) & (kGsPages - 1)) < b.count;
}
} // namespace

/** Decodes one texture level into linear texels and registers them, or reuses the cached lift while
 * its pages are unchanged. */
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

/** Points every level of a texture at its lift. One level that cannot lift leaves the whole texture
 * on the guest path, so a draw never mixes the two across mip levels. */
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

/** Stamps the pages a draw can write, the frame and depth buffers under the primitive and the
 * scissor, before the draw runs. A texture on those pages is stale from here, and a draw never
 * samples a lift of its own target. */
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

/** Decodes the registers of a context into the target of a draw and loads the texture state when
 * the draw is textured. */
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

/** Decodes TEX0, TEX1, CLAMP, MIPTBP and TEXA into the texture state of a draw. */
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
} // namespace dfs::gs_draw

using namespace dfs::gs_draw;

/** Counts the cached texture lifts. */
size_t gs_lift_entries() {
    return g_lift.size();
}

/** Lifts a level of the context's texture and returns its registry handle, for the parity tests. */
uint32_t gs_lift_handle(int ctx, int level) {
    Tex t{};
    setup_tex(t, context_of(ctx));
    g_dirty_n = 0;
    const uint32_t *texels = nullptr;
    if (level < 0 || level > t.max_level)
        return dfs::renderer::kNoTexture;
    return lift_level(t, t.levels[level], texels);
}

/** Reads one texel the guest way as 0xAABBGGRR, the reference the lifts are checked against. */
uint32_t gs_guest_texel(int ctx, int level, int x, int y) {
    Tex t{};
    setup_tex(t, context_of(ctx));
    const TexLevel &l = t.levels[level];
    return texture_color(t, gs_px_read(t.psm, l.tbp, l.tbw, x, y));
}
