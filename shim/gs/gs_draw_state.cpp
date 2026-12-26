// SPDX-License-Identifier: GPL-3.0-or-later
// The shared state of the GS decode: the CLUT cache, the texel lift cache, the decode of the
// registers into the target and texture of a draw, and the hand over of local memory to and from
// the GPU targets.
#include "ee/guest_parts.h"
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
// The texels one step of the CSM2 palette offset covers.
constexpr int kTexclutUnit = 16;
// The bits of a nibble, the mask of one and the mask of the low bits of a palette index row.
constexpr int kNibbleBits = 4;
constexpr int kNibbleMask = 15;
// The layout of a CSM1 palette: the swizzle masks of an entry and the bits of a 16 entry page.
constexpr int kCsm1KeepMask = 0xE7;
constexpr int kCsm1BitA = 0x10;
constexpr int kCsm1BitB = 8;
constexpr int kCsm1ColMask = 7;
constexpr int kCsm1HalfBit = 16;
constexpr int kCsm1RowShift = 3;
constexpr int kCsm1PairShift = 5;
// The unit of a CLUT base pointer in words, as a shift.
constexpr int kCbpShift = 6;
// The shifts that place the fields of a palette load in its cache key.
constexpr int kKeyCbp = 8;
constexpr int kKeyCpsm = 24;
constexpr int kKeyCsm2 = 28;
constexpr int kKeyCsa = 29;
constexpr int kKeyTexclut = 33;
// The offset basis and prime of the 64 bit FNV hash of the palette entries.
constexpr uint64_t kFnvOffset = 1469598103934665603ull;
constexpr uint64_t kFnvPrime = 1099511628211ull;
// The words of a frame buffer or depth buffer base pointer unit.
constexpr uint32_t kBaseUnitWords = 32;
// The span in words after a frame base that a cached palette must not overlap.
constexpr uint32_t kClutOverlapWords = 1024;
// The format a frame register names for 32 bit color with the alternate encoding.
constexpr int kAltPsmct32 = 0x1B;
// The shifts that place the fields of a texture lift in its cache key.
constexpr int kLiftKeyWords = 3;
constexpr int kLiftCps = 8;
constexpr int kLiftAem = 12;
constexpr int kLiftTa0 = 16;
constexpr int kLiftTa1 = 24;
constexpr int kLiftTbp = 32;
constexpr int kLiftTbw = 48;
constexpr int kLiftHeight = 16;
// The mip levels one MIPTBP register holds, and the shift between two of them.
constexpr int kMipsPerReg = 3;
constexpr int kMipStride = 20;
// The sign bit of the 12 bit LOD bias and the fixed point scale of its fraction.
constexpr int kLodSignBit = 0x800;
constexpr float kLodUnit = 16.0f;

/** Tells whether a pixel format is one a GPU target can hold and local memory can mirror. */
bool mirrors_target(int psm) {
    const bool deep = psm == PSMCT32 || psm == PSMCT24;
    return deep || psm == PSMCT16 || psm == PSMCT16S;
}
/** Tells whether a rectangle stays inside the address span of the GS. */
bool in_span(int x, int y, int w, int h) {
    const bool origin = x >= 0 && y >= 0;
    const bool sized = origin && w > 0 && h > 0;
    return sized && x + w <= kGsCoordSpan && y + h <= kGsCoordSpan;
}

/** Pulls the depth a live GPU target holds for a Z buffer rectangle into local memory. The game
 *  reads its Z buffer to find which of its glows stand behind a wall. */
void depth_read(const GsBuffer &buffer, int x, int y, int w, int h) {
    const auto [psm, bp, bw] = buffer;
    const std::vector<uint16_t> depth =
        dfs::renderer::gs_gpu_depth_needed(psm, bp, bw, {x, y, w, h});
    if (depth.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) {
        return;
    }
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            gs_px_store(buffer, x + col, y + row,
                        depth[static_cast<size_t>(row) * static_cast<size_t>(w) +
                              static_cast<size_t>(col)]);
        }
    }
    gs_vram_mark_rect(buffer, {x, y, w, h});
    ++gs_vram_gen;
}
} // namespace

uint64_t gs_lift_lifts, gs_lift_hits;

namespace dfs::gs_draw {
uint64_t g_kinds[kPrimTypes];
dfs::renderer::GsVertex g_q[kMaxVertices];
int g_n = 0;
uint32_t g_clut[2][kClutEntries]; // per context, as RGBA8888 with R in the low byte, A in the high
                                  // byte
bool g_clut_valid[2];
uint64_t g_clut_key[2];
uint64_t g_clut_gen[2];
uint64_t g_clut_hash[2]; // of the loaded entries, part of the key of a lifted indexed texture
uint32_t g_clut_cbp[2];
int8_t g_fbp_field[kFbpPages];
bool g_fbp_field_init = false;

namespace {
/** The decoded CLUT fields of a TEX0 write: the entry count, the palette format and where it sits.
 */
struct ClutDesc {
    int bits, n, cp, cpsm, csa;
    uint32_t cbp;
    bool csm2, clut16;
    uint64_t texclut;
};

/** Reorders a CSM1 palette entry index the way the GS stores the entries of a page. */
constexpr int csm1_swizzle(int entry) {
    return (entry & kCsm1KeepMask) | ((entry & kCsm1BitA) >> 1) | ((entry & kCsm1BitB) << 1);
}

/** Decodes the CLUT fields of TEX0 for an indexed texture of the given index width. */
ClutDesc decode_clut(int bits, uint64_t tex0) {
    ClutDesc d{};
    d.bits = bits;
    d.n = 1 << bits;
    d.cbp = static_cast<uint32_t>(field_of(tex0, kTex0Cbp));
    d.cpsm = static_cast<int>(field_of(tex0, kTex0Cpsm));
    d.csm2 = field_of(tex0, kTex0Csm);
    d.csa = static_cast<int>(field_of(tex0, kTex0Csa));
    d.clut16 = d.cpsm == PSMCT16 || d.cpsm == PSMCT16S;
    d.cp = d.clut16 || d.cpsm == PSMCT24 ? d.cpsm : PSMCT32;
    d.texclut = d.csm2 ? field_of(REG(R_TEXCLUT), kTexclutAll) : 0ull;
    return d;
}

/** Packs everything a palette load reads besides the pages into the key of the cache. */
uint64_t clut_key(const ClutDesc &d) {
    return static_cast<uint64_t>(d.bits) | (static_cast<uint64_t>(d.cbp) << kKeyCbp) |
           (static_cast<uint64_t>(d.cpsm) << kKeyCpsm) |
           (static_cast<uint64_t>(d.csm2) << kKeyCsm2) | (static_cast<uint64_t>(d.csa) << kKeyCsa) |
           (d.texclut << kKeyTexclut);
}

/** Pulls the palette rectangle a live target owns into local memory before the CLUT reads it. */
void sync_clut_pages(const ClutDesc &d) {
    if (d.csm2) {
        const uint32_t cbw = static_cast<uint32_t>(field_of(d.texclut, kTexclutCbw));
        const int cou = static_cast<int>(field_of(d.texclut, kTexclutCou) * kTexclutUnit);
        const int cov = static_cast<int>(field_of(d.texclut, kTexclutCov));
        gs_target_read({d.cp, d.cbp, cbw}, cou, cov, d.n, 1);
        return;
    }
    gs_target_read({d.cp, d.cbp, 1}, 0, 0, kClutSide, kClutSide);
}

/** Loads a 256 entry CSM1 palette of 32 bit colors, which the GS stores swizzled by page. */
void load_csm1_wide(int c, const ClutDesc &d) {
    static constexpr auto csm1_32_off = [] {
        std::array<uint16_t, kClutEntries> table{};
        for (int i = 0; i < kClutEntries; ++i) {
            const int j = csm1_swizzle(i);
            table[static_cast<size_t>(i)] = static_cast<uint16_t>(
                gs_locate(PSMCT32, 0, 1, j & kNibbleMask, j >> kNibbleBits).word);
        }
        return table;
    }();
    const uint32_t base = d.cbp << kCbpShift;
    for (int i = 0; i < kClutEntries; ++i) {
        g_clut[c][i] = gs_vram[(base + csm1_32_off[static_cast<size_t>(i)]) & kVramWordMask];
    }
}

/** Loads a 16 entry CSM1 palette of 32 bit colors, which sits in one row of a page. */
void load_csm1_narrow(int c, const ClutDesc &d) {
    static constexpr auto csm1_4_off = [] {
        std::array<uint16_t, kClut4Entries> table{};
        for (int i = 0; i < kClut4Entries; ++i) {
            const int x = i & kCsm1ColMask;
            const int y = (i & kCsm1BitB) >> kCsm1RowShift;
            table[static_cast<size_t>(i)] =
                static_cast<uint16_t>(gs_locate(PSMCT32, 0, 1, x, y).word);
        }
        return table;
    }();
    const uint32_t base = d.cbp << kCbpShift;
    for (int i = 0; i < kClut4Entries; ++i) {
        g_clut[c][i] = gs_vram[(base + csm1_4_off[static_cast<size_t>(i)]) & kVramWordMask];
    }
}

/** Reads one palette entry through the pixel path of the format the palette is stored in. */
uint32_t read_clut_entry(const ClutDesc &d, int i) {
    if (d.csm2) {
        const uint32_t cbw = static_cast<uint32_t>(field_of(d.texclut, kTexclutCbw));
        const int cou = static_cast<int>(field_of(d.texclut, kTexclutCou) * kTexclutUnit);
        const int cov = static_cast<int>(field_of(d.texclut, kTexclutCov));
        return gs_px_read(d.cp, d.cbp, cbw, cou + i, cov);
    }
    if (d.n == kClut4Entries || d.clut16) {
        const int x = (i & kCsm1ColMask) + ((i & kCsm1HalfBit) >> 1);
        const int y = ((i & kCsm1BitB) >> kCsm1RowShift) + ((i >> kCsm1PairShift) * 2);
        return gs_px_read(d.cp, d.cbp, 1, x, y);
    }
    const int entry =
        std::min((i >> kNibbleBits) + d.csa, kNibbleMask) * kClutSide + (i & kNibbleMask);
    const int j = csm1_swizzle(entry);
    return gs_px_read(d.cp, d.cbp, 1, j & kNibbleMask, j >> kNibbleBits);
}

/** Loads a palette entry by entry through the pixel path, for the layouts the tables do not cover.
 */
void load_clut_general(int c, const ClutDesc &d) {
    for (int i = 0; i < d.n; ++i) {
        g_clut[c][i] = to_rgba(d.cp, read_clut_entry(d, i));
    }
}

/** Hashes the loaded entries of a context, which is part of the key of a lifted indexed texture. */
uint64_t hash_clut(int c, int n) {
    uint64_t hash = kFnvOffset;
    for (int i = 0; i < n; ++i) {
        hash = (hash ^ g_clut[c][i]) * kFnvPrime;
    }
    return hash;
}
} // namespace

/** Loads the palette of an indexed texture from local memory into the CLUT cache of a context. The
 * load is skipped when the key and the memory generation match the cached ones. */
void load_clut(int c, uint64_t tex0) {
    const int bits = static_cast<int>(gs_psm_bits(static_cast<int>(field_of(tex0, kTex0Psm))));
    if (bits > kIndexedBitsMax) {
        return;
    }
    const ClutDesc d = decode_clut(bits, tex0);
    const uint64_t key = clut_key(d);
    if (g_clut_valid[c] && g_clut_gen[c] == gs_vram_gen && g_clut_key[c] == key) {
        return;
    }
    sync_clut_pages(d);
    const bool csm1_wide = !d.csm2 && d.cp == PSMCT32;
    if (csm1_wide && d.n == kClutEntries && d.csa == 0) {
        load_csm1_wide(c, d);
    } else if (!d.csm2 && d.n == kClut4Entries && d.cp == PSMCT32) {
        load_csm1_narrow(c, d);
    } else {
        load_clut_general(c, d);
    }
    g_clut_hash[c] = hash_clut(c, d.n);
    g_clut_key[c] = key;
    g_clut_gen[c] = gs_vram_gen;
    g_clut_cbp[c] = d.cbp;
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
using LiftKey = std::array<uint64_t, kLiftKeyWords>;
std::map<LiftKey, LiftEntry> g_lift;

/** Builds the cache key of one level of a texture from the descriptor words the decode reads. */
LiftKey lift_key(const Tex &t, const TexLevel &l) {
    return {static_cast<uint64_t>(t.psm) | static_cast<uint64_t>(t.cps) << kLiftCps |
                static_cast<uint64_t>(t.aem) << kLiftAem |
                static_cast<uint64_t>(t.ta0) << kLiftTa0 |
                static_cast<uint64_t>(t.ta1) << kLiftTa1 |
                static_cast<uint64_t>(l.tbp) << kLiftTbp | static_cast<uint64_t>(l.tbw) << kLiftTbw,
            static_cast<uint64_t>(l.w) | static_cast<uint64_t>(l.h) << kLiftHeight, t.palette_hash};
}

/** Marks the CLUT cache of each context stale when a frame buffer write lands on its palette. */
void drop_clut_under(uint32_t fbp) {
    for (int k = 0; k < 2; ++k) {
        if (g_clut_valid[k] && (((g_clut_cbp[k] - fbp) & kTbpMask) < kClutOverlapWords)) {
            g_clut_valid[k] = false;
        }
    }
}

/** Decodes the FRAME, ZBUF and SCISSOR registers of a context into the buffers of a draw. */
void decode_buffers(const Ctx &c, dfs::renderer::GsTarget &f) {
    f.fpsm = static_cast<int>(field_of(c.frame, kFramePsm));
    if (f.fpsm == kAltPsmct32) {
        f.fpsm = PSMCT32;
    }
    f.fbp = static_cast<uint32_t>(field_of(c.frame, kFrameFbp)) * kBaseUnitWords;
    f.fbw = static_cast<uint32_t>(field_of(c.frame, kFrameFbw));
    if (!f.fbw) {
        f.fbw = 1;
    }
    drop_clut_under(f.fbp);
    f.fbmask = from_rgba(f.fpsm, static_cast<uint32_t>(field_of(c.frame, kFrameMask)));
    f.zpsm = static_cast<int>(field_of(c.zbuf, kZbufPsm) | kPsmDepthBits);
    f.zbp = static_cast<uint32_t>(field_of(c.zbuf, kZbufZbp)) * kBaseUnitWords;
    f.zmsk = field_of(c.zbuf, kZbufMask);
    f.sx0 = static_cast<int>(field_of(c.scissor, kScissorX0));
    f.sx1 = static_cast<int>(field_of(c.scissor, kScissorX1));
    f.sy0 = static_cast<int>(field_of(c.scissor, kScissorY0));
    f.sy1 = static_cast<int>(field_of(c.scissor, kScissorY1));
    f.half_row = field_of(c.xyoffset, kOffsetYFrac) >= kHalfPixelFrac;
}

/** Decodes the TEST, ALPHA, PABE, COLCLAMP, FBA and FOGCOL registers into the pixel state. */
void decode_pixel_state(const Ctx &c, bool abe, bool fge, dfs::renderer::GsPixelState &s) {
    s.ate = field_of(c.test, kTestAte);
    s.atst = static_cast<int>(field_of(c.test, kTestAtst));
    s.aref = static_cast<int>(field_of(c.test, kTestAref));
    s.afail = static_cast<int>(field_of(c.test, kTestAfail));
    s.date = field_of(c.test, kTestDate);
    s.datm = field_of(c.test, kTestDatm);
    s.zte = field_of(c.test, kTestZte);
    s.ztst = static_cast<int>(field_of(c.test, kTestZtst));
    s.abe = abe;
    s.pabe = REG(R_PABE) & 1;
    s.fge = fge;
    s.colclamp = REG(R_COLCLAMP) & 1;
    s.ab_a = static_cast<int>(field_of(c.alpha, kAlphaA));
    s.ab_b = static_cast<int>(field_of(c.alpha, kAlphaB));
    s.ab_c = static_cast<int>(field_of(c.alpha, kAlphaC));
    s.ab_d = static_cast<int>(field_of(c.alpha, kAlphaD));
    s.fix = static_cast<int>(field_of(c.alpha, kAlphaFix));
    s.fogcol = static_cast<uint32_t>(field_of(REG(R_FOGCOL), kFogColor));
    s.fba = c.fba & 1;
}

/** Decodes the mip levels of a texture from TEX0, CLAMP and the two MIPTBP registers. */
void setup_levels(Tex &t, const Ctx &c) {
    const int tw = static_cast<int>(field_of(c.tex0, kTex0Tw));
    const int th = static_cast<int>(field_of(c.tex0, kTex0Th));
    const uint64_t mip1 = REG(c.c ? R_MIPTBP1_2 : R_MIPTBP1_1);
    const uint64_t mip2 = REG(c.c ? R_MIPTBP2_2 : R_MIPTBP2_1);
    for (int i = 0; i <= t.max_level; ++i) {
        const uint64_t mips = i <= kMipsPerReg ? mip1 : mip2;
        const uint64_t bp = i == 0 ? c.tex0 : mips >> (((i - 1) % kMipsPerReg) * kMipStride);
        TexLevel &level = t.levels[i];
        level.tbp = static_cast<uint32_t>(field_of(bp, kTex0Tbp));
        level.tbw = std::max<uint32_t>(static_cast<uint32_t>(field_of(bp, kTex0Tbw)), 1);
        level.w = 1 << std::max(0, tw - i);
        level.h = 1 << std::max(0, th - i);
        level.minu = static_cast<int>(field_of(c.clamp, kClampMinU) >> i);
        level.maxu = static_cast<int>(field_of(c.clamp, kClampMaxU) >> i);
        level.minv = static_cast<int>(field_of(c.clamp, kClampMinV) >> i);
        level.maxv = static_cast<int>(field_of(c.clamp, kClampMaxV) >> i);
        level.handle = dfs::renderer::kNoTexture;
    }
}
} // namespace

/** Decodes one texture level into linear texels and registers them, or reuses the cached lift while
 * its pages are unchanged. */
dfs::renderer::TextureHandle lift_level(const Tex &t, const TexLevel &l) {
    namespace renderer = dfs::renderer;
    if (l.w > kLiftLimit || l.h > kLiftLimit) {
        return renderer::kNoTexture;
    }
    if (renderer::gs_gpu_target_covers(t.psm, l.tbp, l.tbw, {l.w, l.h})) {
        return renderer::kNoTexture;
    }
    const GsPageSpan span = gs_rect_pages({t.psm, l.tbp, l.tbw}, {0, 0, l.w, l.h});
    const LiftKey key = lift_key(t, l);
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
    for (int y = 0; y < l.h; ++y) {
        for (int x = 0; x < l.w; ++x) {
            px[static_cast<size_t>(y) * static_cast<size_t>(l.w) + static_cast<size_t>(x)] =
                texture_color(t, gs_px_read(t.psm, l.tbp, l.tbw, x, y));
        }
    }
    const renderer::TextureHandle handle =
        renderer::register_texture(static_cast<uint32_t>(l.w), static_cast<uint32_t>(l.h), px);
    if (!renderer::texture(handle)) {
        return renderer::kNoTexture;
    }
    ++gs_lift_lifts;
    g_lift[key] = {handle, epoch, gs_span_stamp(span), gs_write_clock};
    return handle;
}

/** Points every level of a texture at its lift, from level zero up to the first level that cannot
 * lift. A texture whose level zero cannot lift is sampled by the bridge from the target that owns
 * its pages. */
void lift_tex(Tex &t) {
    for (TexLevel &l : t.levels) {
        l.handle = dfs::renderer::kNoTexture;
    }
    for (int i = 0; i <= t.max_level; ++i) {
        t.levels[i].handle = lift_level(t, t.levels[i]);
        if (t.levels[i].handle == dfs::renderer::kNoTexture) {
            return;
        }
    }
}

/** Decodes the registers of a context into the target of a draw and loads the texture state when
 * the draw is textured. */
Target make_target(const Ctx &c, bool tme, bool abe, bool fge) {
    Target T{};
    decode_buffers(c, T.frame);
    decode_pixel_state(c, abe, fge, T.state);
    T.tme = tme;
    if (tme) {
        setup_tex(T.tex, c);
        lift_tex(T.tex);
    }
    return T;
}

/** Decodes TEX0, TEX1, CLAMP, MIPTBP and TEXA into the texture state of a draw. */
void setup_tex(Tex &t, const Ctx &c) {
    t.psm = static_cast<int>(field_of(c.tex0, kTex0Psm));
    t.palette = gs_psm_bits(t.psm) <= kIndexedBitsMax ? g_clut[c.c] : nullptr;
    t.palette_hash = t.palette ? g_clut_hash[c.c] : 0;
    t.cps = t.palette ? static_cast<int>(field_of(c.tex0, kTex0Cpsm)) : t.psm;
    t.tcc = field_of(c.tex0, kTex0Tcc);
    t.tfx = static_cast<int>(field_of(c.tex0, kTex0Tfx));
    t.wms = static_cast<int>(field_of(c.clamp, kClampWms));
    t.wmt = static_cast<int>(field_of(c.clamp, kClampWmt));
    t.mag_linear = field_of(c.tex1, kTex1MagLinear);
    t.min_filter = static_cast<int>(field_of(c.tex1, kTex1MinFilter));
    t.max_level = std::min<int>(static_cast<int>(field_of(c.tex1, kTex1MaxLevel)), kMipLevels - 1);
    t.lod_bias = static_cast<float>(static_cast<int>(field_of(c.tex1, kTex1LodBias) ^ kLodSignBit) -
                                    kLodSignBit) /
                 kLodUnit;
    const uint64_t ta = REG(R_TEXA);
    t.ta0 = static_cast<uint32_t>(field_of(ta, kTexaTa0));
    t.aem = field_of(ta, kTexaAem);
    t.ta1 = static_cast<uint32_t>(field_of(ta, kTexaTa1));
    setup_levels(t, c);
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
    if (level < 0 || level > t.max_level) {
        return dfs::renderer::kNoTexture;
    }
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
    if (gs_is_z(psm) && in_span(x, y, w, h)) {
        depth_read(buffer, x, y, w, h);
        return;
    }
    if (!mirrors_target(psm) || !in_span(x, y, w, h)) {
        return;
    }
    if (!dfs::renderer::gs_gpu_target_covers(psm, bp, bw, {x + w, y + h})) {
        return;
    }
    const std::vector<uint32_t> px = dfs::renderer::gs_gpu_vram_needed(psm, bp, bw, {x, y, w, h});
    if (px.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) {
        return;
    }
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            gs_px_store({psm, bp, bw}, x + col, y + row,
                        from_rgba(psm, px[static_cast<size_t>(row) * static_cast<size_t>(w) +
                                          static_cast<size_t>(col)]));
        }
    }
    gs_vram_mark_rect(buffer, {x, y, w, h});
    ++gs_vram_gen;
}

/** Pushes the pixels of a rectangle of local memory into the live GPU target that owns it. */
void gs_target_write(const GsBuffer &buffer, int x, int y, int w, int h) {
    const auto [psm, bp, bw] = buffer;
    if (!mirrors_target(psm) || !in_span(x, y, w, h)) {
        return;
    }
    if (!dfs::renderer::gs_gpu_target_covers(psm, bp, bw, {x + w, y + h})) {
        return;
    }
    std::vector<uint32_t> px(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            px[static_cast<size_t>(row) * static_cast<size_t>(w) + static_cast<size_t>(col)] =
                to_rgba(psm, gs_px_read(psm, bp, bw, x + col, y + row));
        }
    }
    dfs::renderer::gs_gpu_vram_written(psm, bp, bw, {x, y, w, h}, px);
}

// A load drops the palettes, which the next draw reads again from local memory.
void walk_gs_draw(dfs::guest::StateIo &io) {
    using namespace dfs::gs_draw;
    for (dfs::renderer::GsVertex &v : g_q) {
        dfs::guest::fields(io, v.x, v.y, v.z, v.r, v.g, v.b, v.a, v.s, v.t, v.q, v.f, v.uv);
    }
    dfs::guest::fields(io, g_n, g_fbp_field, g_fbp_field_init);
    if (io.loading()) {
        g_clut_valid[0] = g_clut_valid[1] = false;
    }
}
