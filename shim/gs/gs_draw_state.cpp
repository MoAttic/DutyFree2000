// SPDX-License-Identifier: GPL-3.0-or-later
// The shared state of the GS decode: the CLUT cache, the texel lift cache, the decode of the
// registers into the target and texture of a draw, and the hand over of local memory to and from
// the GPU targets.
#include "gs/gs_draw_setup.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include <algorithm>
#include <array>
#include <map>
#include <vector>

namespace {
// The largest side of a texture the lift decodes, in texels.
constexpr int kLiftLimit = 1024;
// The pixels of a CSM1 palette in one rectangle: 16 by 16 entries.
constexpr int kClutSide = 16;
/** Tells whether a pixel format is one a GPU target can hold and local memory can mirror. */
bool mirrors_target(int psm) {
    return psm == PSMCT32 || psm == PSMCT24 || psm == PSMCT16 || psm == PSMCT16S;
}
/** Tells whether a rectangle stays inside the address span of the GS. */
bool in_span(int x, int y, int w, int h) {
    return x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= kGsCoordSpan && y + h <= kGsCoordSpan;
}
} // namespace

uint64_t gs_lift_lifts, gs_lift_hits;

namespace dfs::gs_draw {
uint64_t g_kinds[8];
dfs::renderer::GsVertex g_q[3];
int g_n = 0;
uint32_t g_clut[2][256]; // per context, as RGBA8888 with R in the low byte, A in the high byte
bool g_clut_valid[2];
uint64_t g_clut_key[2];
uint64_t g_clut_gen[2];
uint64_t g_clut_hash[2]; // of the loaded entries, part of the key of a lifted indexed texture
uint32_t g_clut_cbp[2];
int8_t g_fbp_field[512];
bool g_fbp_field_init = false;

/** Pulls the palette rectangle a live target owns into local memory before the CLUT reads it. */
static void sync_clut_pages(int cp, uint32_t cbp, bool csm2, uint64_t texclut, int entries) {
    if (csm2) {
        const uint32_t cbw = texclut & 63;
        const int cou = static_cast<int>(((texclut >> 6) & 63) * 16);
        const int cov = static_cast<int>((texclut >> 12) & 1023);
        gs_target_read({cp, cbp, cbw}, cou, cov, entries, 1);
        return;
    }
    gs_target_read({cp, cbp, 1}, 0, 0, kClutSide, kClutSide);
}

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
    sync_clut_pages(cp, cbp, csm2, texclut, n);
    static constexpr auto csm1_32_off = [] {
        std::array<uint16_t, 256> table{};
        for (int i = 0; i < 256; ++i) {
            const int j = (i & 0xE7) | ((i & 0x10) >> 1) | ((i & 8) << 1);
            table[i] = static_cast<uint16_t>(gs_locate(PSMCT32, 0, 1, j & 15, j >> 4).word);
        }
        return table;
    }();
    if (!csm2 && n == 256 && cp == PSMCT32 && csa == 0) {
        const uint32_t base = cbp << 6;
        for (int i = 0; i < 256; ++i)
            g_clut[c][i] = gs_vram[(base + csm1_32_off[i]) & 0xFFFFFu];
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
        for (int i = 0; i < 16; ++i)
            g_clut[c][i] = gs_vram[(base + csm1_4_off[i]) & 0xFFFFFu];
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
            g_clut[c][i] = to_rgba(cp, v);
        }
    }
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
} // namespace

/** Decodes one texture level into linear texels and registers them, or reuses the cached lift while
 * its pages are unchanged. */
dfs::renderer::TextureHandle lift_level(const Tex &t, const TexLevel &l) {
    namespace renderer = dfs::renderer;
    if (l.w > kLiftLimit || l.h > kLiftLimit)
        return renderer::kNoTexture;
    if (renderer::gs_gpu_target_covers(t.psm, l.tbp, l.tbw, {l.w, l.h}))
        return renderer::kNoTexture;
    const GsPageSpan span = gs_rect_pages(t.psm, l.tbp, l.tbw, 0, 0, l.w, l.h);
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
            if (renderer::texture(e.handle)) {
                e.checked = gs_write_clock;
                ++gs_lift_hits;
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
    if (!renderer::texture(handle))
        return renderer::kNoTexture;
    ++gs_lift_lifts;
    g_lift[key] = {handle, epoch, gs_span_stamp(span), gs_write_clock};
    return handle;
}

/** Points every level of a texture at its lift, from level zero up to the first level that cannot
 * lift. A texture whose level zero cannot lift is sampled by the bridge from the target that owns
 * its pages. */
void lift_tex(Tex &t) {
    for (TexLevel &l : t.levels)
        l.handle = dfs::renderer::kNoTexture;
    for (int i = 0; i <= t.max_level; ++i) {
        t.levels[i].handle = lift_level(t, t.levels[i]);
        if (t.levels[i].handle == dfs::renderer::kNoTexture)
            return;
    }
}

/** Decodes the registers of a context into the target of a draw and loads the texture state when
 * the draw is textured. */
Target make_target(const Ctx &c, bool tme, bool abe, bool fge) {
    Target T{};
    dfs::renderer::GsTarget &f = T.frame;
    f.fpsm = (c.frame >> 24) & 63;
    if (f.fpsm == 0x1B)
        f.fpsm = PSMCT32;
    f.fbp = (uint32_t)(c.frame & 0x1FF) * 32;
    f.fbw = (uint32_t)((c.frame >> 16) & 63);
    if (!f.fbw)
        f.fbw = 1;
    for (int k = 0; k < 2; ++k) {
        if (g_clut_valid[k] && (((g_clut_cbp[k] - f.fbp) & 0x3FFFu) < 1024u))
            g_clut_valid[k] = false;
    }
    f.fbmask = from_rgba(f.fpsm, static_cast<uint32_t>(c.frame >> 32));
    f.zpsm = (int)(((c.zbuf >> 24) & 15) | 0x30);
    f.zbp = (uint32_t)(c.zbuf & 0x1FF) * 32;
    f.zmsk = (c.zbuf >> 32) & 1;
    f.sx0 = (int)(c.scissor & 0x7FF);
    f.sx1 = (int)((c.scissor >> 16) & 0x7FF);
    f.sy0 = (int)((c.scissor >> 32) & 0x7FF);
    f.sy1 = (int)((c.scissor >> 48) & 0x7FF);
    dfs::renderer::GsPixelState &s = T.state;
    s.ate = c.test & 1;
    s.atst = (c.test >> 1) & 7;
    s.aref = (c.test >> 4) & 255;
    s.afail = (c.test >> 12) & 3;
    s.date = (c.test >> 14) & 1;
    s.datm = (c.test >> 15) & 1;
    s.zte = (c.test >> 16) & 1;
    s.ztst = (c.test >> 17) & 3;
    s.abe = abe;
    s.pabe = REG(R_PABE) & 1;
    s.fge = fge;
    s.colclamp = REG(R_COLCLAMP) & 1;
    s.ab_a = c.alpha & 3;
    s.ab_b = (c.alpha >> 2) & 3;
    s.ab_c = (c.alpha >> 4) & 3;
    s.ab_d = (c.alpha >> 6) & 3;
    s.fix = (int)((c.alpha >> 32) & 255);
    s.fogcol = (uint32_t)REG(R_FOGCOL) & 0xFFFFFF;
    s.fba = c.fba & 1;
    T.tme = tme;
    if (tme) {
        setup_tex(T.tex, c);
        lift_tex(T.tex);
    }
    return T;
}

/** Decodes TEX0, TEX1, CLAMP, MIPTBP and TEXA into the texture state of a draw. */
void setup_tex(Tex &t, const Ctx &c) {
    t.psm = (c.tex0 >> 20) & 63;
    t.palette = gs_psm_bits(t.psm) <= 8 ? g_clut[c.c] : nullptr;
    t.palette_hash = t.palette ? g_clut_hash[c.c] : 0;
    t.cps = t.palette ? (c.tex0 >> 51) & 15 : t.psm;
    t.tcc = (c.tex0 >> 34) & 1;
    t.tfx = (c.tex0 >> 35) & 3;
    t.wms = c.clamp & 3;
    t.wmt = (c.clamp >> 2) & 3;
    t.mag_linear = (c.tex1 >> 5) & 1;
    t.min_filter = (c.tex1 >> 6) & 7;
    t.max_level = std::min<int>((c.tex1 >> 2) & 7, 6);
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
        level.w = 1 << std::max(0, tw - i);
        level.h = 1 << std::max(0, th - i);
        level.minu = ((c.clamp >> 4) & 0x3FF) >> i;
        level.maxu = ((c.clamp >> 14) & 0x3FF) >> i;
        level.minv = ((c.clamp >> 24) & 0x3FF) >> i;
        level.maxv = ((c.clamp >> 34) & 0x3FF) >> i;
        level.handle = dfs::renderer::kNoTexture;
    }
}
} // namespace dfs::gs_draw

using namespace dfs::gs_draw;

/** Counts the cached texture lifts. */
size_t gs_lift_entries() {
    return g_lift.size();
}

/** Lifts a level of the context's texture and returns its registry handle, for the tests. */
uint32_t gs_lift_handle(int ctx, int level) {
    Tex t{};
    setup_tex(t, context_of(ctx));
    if (level < 0 || level > t.max_level)
        return dfs::renderer::kNoTexture;
    return lift_level(t, t.levels[level]);
}

/** Reads one texel the guest way as 0xAABBGGRR, the reference the lifts are checked against. */
uint32_t gs_guest_texel(int ctx, int level, int x, int y) {
    Tex t{};
    setup_tex(t, context_of(ctx));
    const TexLevel &l = t.levels[level];
    return texture_color(t, gs_px_read(t.psm, l.tbp, l.tbw, x, y));
}

/** Pulls the pixels of a rectangle that a live GPU target owns into local memory. */
void gs_target_read(const GsBuffer &buffer, int x, int y, int w, int h) {
    const auto [psm, bp, bw] = buffer;
    if (!mirrors_target(psm) || !in_span(x, y, w, h))
        return;
    if (!dfs::renderer::gs_gpu_target_covers(psm, bp, bw, {x + w, y + h}))
        return;
    const std::vector<uint32_t> px = dfs::renderer::gs_gpu_vram_needed(psm, bp, bw, {x, y, w, h});
    if (px.size() < static_cast<size_t>(w) * static_cast<size_t>(h))
        return;
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col)
            gs_px_store({psm, bp, bw}, x + col, y + row,
                        from_rgba(psm, px[static_cast<size_t>(row) * w + col]));
    gs_vram_mark_rect(psm, bp, bw, x, y, w, h);
    ++gs_vram_gen;
}

/** Pushes the pixels of a rectangle of local memory into the live GPU target that owns it. */
void gs_target_write(const GsBuffer &buffer, int x, int y, int w, int h) {
    const auto [psm, bp, bw] = buffer;
    if (!mirrors_target(psm) || !in_span(x, y, w, h))
        return;
    if (!dfs::renderer::gs_gpu_target_covers(psm, bp, bw, {x + w, y + h}))
        return;
    std::vector<uint32_t> px(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col)
            px[static_cast<size_t>(row) * w + col] =
                to_rgba(psm, gs_px_read(psm, bp, bw, x + col, y + row));
    dfs::renderer::gs_gpu_vram_written(psm, bp, bw, {x, y, w, h}, px);
}
