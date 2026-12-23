// SPDX-License-Identifier: GPL-3.0-or-later
// The Phase 3 texel lift: guest textures and CLUTs decoded once from GS memory into linear native
// records. Proves exact parity with the guest decoder and with the guest sampling path for every
// texture format and CLUT layout, one native handle across repeated draws, invalidation by every
// kind of VRAM write and CLUT update, render to texture, and a cache with no fixed count.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_native.h"
#include "shim.h"

PS2Runtime *g_rt;
uint8_t *g_ram;
void shim_missing(const std::string &name) {
    std::fprintf(stderr, "Missing shim call %s\n", name.c_str());
    std::exit(1);
}
void k_intc_raise(int) {}
uint64_t k_vblank_count() {
    return 0;
}

namespace renderer = dfs::renderer;

static int failures, checks;
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        ++checks;                                                                                  \
        if (!(expr)) {                                                                             \
            ++failures;                                                                            \
            std::fprintf(stderr, "Line %d failed: %s\n", __LINE__, #expr);                         \
        }                                                                                          \
    } while (0)

static void reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
    dfs::gs::drain();
}

static uint32_t rng_state = 12345;
static uint32_t rnd() {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state ^ (rng_state >> 15);
}

constexpr int kTexture = 0x1000, kPalette = 0x1800;
constexpr int kTextured = (1 << 4) | (1 << 8); // TME and FST

static void target(int psm = PSMCT32) {
    std::memset(gs_reg, 0, sizeof gs_reg);
    std::memset(gs_vram, 0, 4 * 1024 * 1024);
    gs_vram_mark_all();
    reg(R_FRAME_1, 2ull << 16 | uint64_t(psm) << 24);
    reg(R_ZBUF_1, 0x40 | 1ull << 32);
    reg(R_COLCLAMP, 1);
    reg(R_SCISSOR_1, 127ull << 16 | 127ull << 48);
}

static uint64_t tex0(int bp, int bw, int psm, int tw, int th, bool decal = true) {
    return uint64_t(bp) | uint64_t(bw) << 14 | uint64_t(psm) << 20 | uint64_t(tw) << 26 |
           uint64_t(th) << 30 | 1ull << 34 | (decal ? 1ull << 35 : 0);
}

static void vertex(int x, int y, int u = 0, int v = 0) {
    reg(R_UV, uint64_t(u * 16) | uint64_t(v * 16) << 16);
    reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16);
}

static void sprite(int w, int h, int tw, int th) {
    reg(R_PRIM, 6 | kTextured);
    vertex(0, 0);
    vertex(w, h, tw, th);
}

static void triangle(int w, int h, int tw, int th) {
    reg(R_PRIM, 3 | kTextured);
    vertex(0, 0, 0, 0);
    vertex(w, 0, tw, 0);
    vertex(0, h, 0, th);
}

static void fill(int psm, int bp, int bw, int w, int h) {
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            gs_px_write(psm, bp, bw, x, y, rnd());
}

static std::vector<uint32_t> frame() {
    std::vector<uint32_t> px;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x)
            px.push_back(gs_px_read(PSMCT32, 0, 2, x, y));
    return px;
}

static void clear_frame() {
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x)
            gs_px_write(PSMCT32, 0, 2, x, y, 0);
}

struct Format {
    int psm, cpsm;
    bool csm2;
    const char *name;
};

// Every texture format, and each indexed one under every CLUT pixel format in CSM1 and CSM2.
static std::vector<Format> formats() {
    std::vector<Format> list = {{PSMCT32, 0, false, "CT32"},
                                {PSMCT24, 0, false, "CT24"},
                                {PSMCT16, 0, false, "CT16"},
                                {PSMCT16S, 0, false, "CT16S"}};
    for (int psm : {PSMT8, PSMT4})
        for (int cpsm : {PSMCT32, PSMCT24, PSMCT16, PSMCT16S})
            for (bool csm2 : {false, true})
                list.push_back({psm, cpsm, csm2, psm == PSMT8 ? "T8" : "T4"});
    return list;
}

static uint64_t setup_case(const Format &f, int csa, bool decal) {
    target();
    constexpr int tw = 5, th = 4; // 32 by 16
    fill(f.psm, kTexture, 2, 1 << tw, 1 << th);
    uint64_t t0 = tex0(kTexture, 2, f.psm, tw, th, decal);
    if (f.psm == PSMT8 || f.psm == PSMT4) {
        if (f.csm2) {
            fill(f.cpsm, kPalette, 4, 256, 8);
            reg(R_TEXCLUT, 4 | 0 << 6 | 3 << 12);
        } else {
            fill(f.cpsm, kPalette, 1, 16, 16);
        }
        t0 |= uint64_t(kPalette) << 37 | uint64_t(f.cpsm) << 51 | (f.csm2 ? 1ull << 55 : 0) |
              uint64_t(csa) << 56 | 1ull << 61;
    }
    reg(R_TEXA, 0x20 | 1 << 15 | 0x70ull << 32);
    reg(R_TEX0_1, t0);
    return t0;
}

// Every lifted texel is the texel of the guest decoder.
static void texel_parity() {
    int cases = 0;
    for (const Format &f : formats())
        for (int csa : {0, 7}) {
            setup_case(f, csa, true);
            const uint32_t handle = gs_lift_handle(0, 0);
            CHECK(handle != renderer::kNoTexture);
            const renderer::Texture *t = renderer::texture(handle);
            CHECK(t && t->width == 32 && t->height == 16);
            if (!t)
                continue;
            bool same = true;
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 32; ++x)
                    same &= t->texels[size_t(y) * 32 + x] == gs_guest_texel(0, 0, x, y);
            CHECK(same);
            ++cases;
        }
    CHECK(cases == 2 * (4 + 2 * 4 * 2));
    // The formats against their definition, apart from the guest decoder.
    setup_case({PSMCT32, 0, false, "CT32"}, 0, true);
    const renderer::Texture *t = renderer::texture(gs_lift_handle(0, 0));
    CHECK(t && t->texels[5 * 32 + 3] == gs_px_read(PSMCT32, kTexture, 2, 3, 5));
    setup_case({PSMCT24, 0, false, "CT24"}, 0, true);
    t = renderer::texture(gs_lift_handle(0, 0));
    uint32_t raw = gs_px_read(PSMCT24, kTexture, 2, 4, 2) & 0xFFFFFF;
    CHECK(t && t->texels[2 * 32 + 4] == (raw ? (raw | 0x20u << 24) : 0u));
    setup_case({PSMT8, PSMCT32, false, "T8"}, 0, true);
    t = renderer::texture(gs_lift_handle(0, 0));
    const uint32_t index = gs_px_read(PSMT8, kTexture, 2, 9, 3);
    const int j = (index & 0xE7) | ((index & 0x10) >> 1) | ((index & 8) << 1);
    CHECK(t && t->texels[3 * 32 + 9] == gs_px_read(PSMCT32, kPalette, 1, j & 15, j >> 4));
}

// Drawing from the lift gives the frame the guest sampling path gives.
static void draw_parity() {
    for (const Format &f : formats())
        for (int variant = 0; variant < 3; ++variant) {
            const bool linear = variant > 0, modulate = variant == 2;
            const uint64_t t0 = setup_case(f, 3, !modulate);
            reg(R_TEX0_1, modulate ? t0 & ~(1ull << 35) : t0);
            reg(R_TEX1_1, linear ? (1ull << 5 | 1ull << 6) : 0);
            reg(R_RGBAQ, 0x80808080);
            for (int shape = 0; shape < 3; ++shape) {
                std::vector<uint32_t> out[2];
                for (int lifted = 0; lifted < 2; ++lifted) {
                    gs_lift_enabled = lifted;
                    clear_frame();
                    const uint64_t lifts = gs_lift_lifts, hits = gs_lift_hits;
                    if (shape == 0)
                        sprite(64, 32, 32, 16);
                    else if (shape == 1)
                        triangle(64, 32, 32, 16);
                    else // coordinates past the texture edge, so the lift wraps like the guest
                        triangle(64, 32, 80, 40);
                    out[lifted] = frame();
                    CHECK((gs_lift_lifts + gs_lift_hits != lifts + hits) == (lifted != 0));
                }
                gs_lift_enabled = true;
                CHECK(out[0] == out[1]);
                CHECK(std::any_of(out[0].begin(), out[0].end(), [](uint32_t v) { return v; }));
            }
        }
}

// A modulated sprite blended over a 16 bit frame with the depth mask on takes its own span for a
// lifted texture. It leaves the same frame the guest decoder does, for both blend sources, both
// filters and with the dither on or off.
static void blended_sprite_parity() {
    struct Mode {
        int colclamp, fba;
        uint32_t rgba;
        uint64_t ta0;
    };
    // Clamped and wrapped, frame alpha forced, no alpha, partial alpha, full alpha and a
    // modulation above one, with texels of zero alpha and of the TA0 alpha.
    const Mode modes[] = {
        {1, 0, 0x80708090, 0x20},
        {0, 0, 0x80708090, 0x20},
        {1, 1, 0x80708090, 0},
        {0, 1, 0xFFFFFFFF, 0x20},
        {1, 0, 0x00FFFFFF, 0},
        {0, 0, 0x30F0A060, 0},
        {1, 1, 0xC0FF80FF, 0x20},
        {1, 0, 0x80FFFFFF, 0},
        // Modulation so small that filtered texels with alpha still truncate to zero.
        {1, 0, 0x02FFFFFF, 0x20},
        {0, 1, 0x01F0A060, 0x20}};
    for (int psm : {PSMT8, PSMCT32, PSMCT16})
        for (int blend_b : {1, 2})
            for (int linear = 0; linear < 2; ++linear)
                for (int dither = 0; dither < 2; ++dither)
                    for (const Mode &m : modes)
                        // Origins that start the four pixel groups on every alignment, with tails.
                        for (int origin : {2, 3, 5}) {
                            std::vector<uint32_t> out[2];
                            for (int lifted = 0; lifted < 2; ++lifted) {
                                const Format f = {psm, PSMCT32, false, "blend"};
                                rng_state = 777;
                                const uint64_t t0 = setup_case(f, 0, false);
                                reg(R_FRAME_1, 2ull << 16 | uint64_t(PSMCT16) << 24);
                                fill(PSMCT16, 0, 2, 64, 32);
                                reg(R_TEXA, m.ta0 | 1 << 15 | 0x70ull << 32);
                                reg(R_TEX0_1, t0 & ~(1ull << 35));
                                reg(R_TEX1_1, linear ? (1ull << 5 | 1ull << 6) : 0);
                                reg(R_ALPHA_1, uint64_t(blend_b) << 2 | 1ull << 6);
                                reg(R_COLCLAMP, m.colclamp);
                                reg(R_FBA_1, m.fba);
                                reg(R_DTHE, dither);
                                reg(R_DIMX, 0x6A5C17B3D2E94F80ull);
                                reg(R_RGBAQ, m.rgba);
                                gs_lift_enabled = lifted;
                                reg(R_PRIM, 6 | kTextured | 1 << 6);
                                vertex(origin, 1);
                                vertex(origin + 55 + origin % 3, 30, 32, 16);
                                std::vector<uint32_t> px;
                                for (int y = 0; y < 32; ++y)
                                    for (int x = 0; x < 64; ++x)
                                        px.push_back(gs_px_read(PSMCT16, 0, 2, x, y));
                                out[lifted] = px;
                            }
                            gs_lift_enabled = true;
                            CHECK(out[0] == out[1]);
                        }
}

static void stq_vertex(int x, int y, float s, float t, float q, uint32_t rgba = 0x80A0C0E0u) {
    uint32_t sb, tb, qb;
    std::memcpy(&sb, &s, 4);
    std::memcpy(&tb, &t, 4);
    std::memcpy(&qb, &q, 4);
    reg(R_ST, uint64_t(sb) | uint64_t(tb) << 32);
    reg(R_RGBAQ, uint64_t(rgba) | uint64_t(qb) << 32);
    reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16);
}

// A modulated source only triangle with perspective coordinates takes the four wide lifted span.
// It leaves the frame the guest decoder does for repeat and clamp on each axis, for coordinates
// that land on texel centers, magnify, shrink, go negative, run past the edge and divide by a
// changing Q, over both frame depths.
static void lifted_triangle_parity(bool gouraud) {
    struct Shape {
        float s0, t0, s1, t1, s2, t2, q0, q1, q2;
    };
    const Shape shapes[] = {
        {0, 0, 1, 0, 0, 1, 1, 1, 1},                       // 2 pixels per texel
        {0, 0, 2, 0, 0, 2, 1, 1, 1},                       // one pixel per texel, texel centers
        {0, 0, 4, 0, 0, 4, 1, 1, 1},                       // shrinking
        {-1.3f, -0.7f, 2.5f, -0.7f, -1.3f, 3.1f, 1, 1, 1}, // negative and past the edge
        {0, 0, 1, 0, 0, 1, 1, 2, 4},                       // perspective
        {0.1f, 0.2f, 3, 0.2f, 0.1f, 3, 0.5f, 1.5f, 2.5f},  // perspective and wrapped
        {-40, -30, 40, -30, -40, 30, 1, 1, 1},             // far outside the clamp
    };
    const uint32_t ca = gouraud ? 0x20F0A010u : 0x80A0C0E0u;
    const uint32_t cb = gouraud ? 0xF040E0C0u : 0x80A0C0E0u;
    const uint32_t cc = gouraud ? 0x90FF3070u : 0x80A0C0E0u;
    const uint64_t prim = 3 | 1 << 4 | 1 << 6 | (gouraud ? 1 << 3 : 0);
    int engaged = 0;
    for (int psm : {PSMCT32, PSMCT16, PSMT8})
        for (int fpsm : {PSMCT16, PSMCT32})
            for (int wms = 0; wms < 2; ++wms)
                for (int wmt = 0; wmt < 2; ++wmt)
                    for (const Shape &sh : shapes) {
                        std::vector<uint32_t> out[2];
                        for (int lifted = 0; lifted < 2; ++lifted) {
                            const Format f = {psm, PSMCT32, false, "tri"};
                            rng_state = 4242;
                            const uint64_t t0 = setup_case(f, 0, false);
                            reg(R_FRAME_1, 2ull << 16 | uint64_t(fpsm) << 24);
                            fill(fpsm, 0, 2, 64, 32);
                            reg(R_TEXA, 0x20 | 1 << 15 | 0x70ull << 32);
                            reg(R_TEX0_1, t0 & ~(1ull << 35));
                            reg(R_TEX1_1, 1ull << 5 | 1ull << 6);
                            reg(R_CLAMP_1, uint64_t(wms) | uint64_t(wmt) << 2);
                            reg(R_ALPHA_1, 2ull << 2 | 2ull << 6);
                            reg(R_COLCLAMP, 1);
                            gs_lift_enabled = lifted;
                            const uint64_t before = gs_lift_lifts + gs_lift_hits;
                            reg(R_PRIM, prim);
                            stq_vertex(0, 0, sh.s0, sh.t0, sh.q0, ca);
                            stq_vertex(64, 0, sh.s1, sh.t1, sh.q1, cb);
                            stq_vertex(0, 32, sh.s2, sh.t2, sh.q2, cc);
                            reg(R_PRIM, prim);
                            stq_vertex(64, 0, sh.s1, sh.t1, sh.q1, cb);
                            stq_vertex(64, 32, sh.s1 + sh.s2 - sh.s0, sh.t1 + sh.t2 - sh.t0, sh.q1,
                                       ca);
                            stq_vertex(0, 32, sh.s2, sh.t2, sh.q2, cc);
                            engaged += (gs_lift_lifts + gs_lift_hits != before) == (lifted != 0);
                            std::vector<uint32_t> px;
                            for (int y = 0; y < 32; ++y)
                                for (int x = 0; x < 64; ++x)
                                    px.push_back(gs_px_read(fpsm, 0, 2, x, y));
                            out[lifted] = px;
                        }
                        gs_lift_enabled = true;
                        CHECK(out[0] == out[1]);
                    }
    CHECK(engaged == 2 * 3 * 2 * 2 * 2 * int(sizeof shapes / sizeof shapes[0]));
}

// Mip levels lift one handle each and match the guest decoder.
static void mip_levels() {
    target();
    fill(PSMCT32, 0x400, 2, 64, 32);
    fill(PSMCT32, 0x440, 1, 32, 16);
    reg(R_TEX1_1, 1ull << 2); // two levels
    reg(R_TEX0_1, tex0(0x400, 2, PSMCT32, 6, 5));
    reg(R_MIPTBP1_1, 0x440 | 1ull << 14);
    const uint32_t a = gs_lift_handle(0, 0), b = gs_lift_handle(0, 1);
    CHECK(a != renderer::kNoTexture && b != renderer::kNoTexture && a != b);
    const renderer::Texture *t = renderer::texture(b);
    CHECK(t && t->width == 32 && t->height == 16);
    bool same = t != nullptr;
    for (int y = 0; t && y < 16; ++y)
        for (int x = 0; x < 32; ++x)
            same &= t->texels[size_t(y) * 32 + x] == gs_guest_texel(0, 1, x, y);
    CHECK(same);
}

// Repeated draws share one handle and one lift.
static void cache_reuse() {
    const Format f = {PSMT8, PSMCT32, false, "T8"};
    setup_case(f, 0, true);
    const size_t textures = renderer::texture_count();
    const uint64_t lifts = gs_lift_lifts, hits = gs_lift_hits;
    const uint32_t first = gs_lift_handle(0, 0);
    const size_t entries = gs_lift_entries();
    for (int i = 0; i < 6; ++i) {
        sprite(64, 32, 32, 16);
        CHECK(gs_lift_handle(0, 0) == first);
    }
    CHECK(renderer::texture_count() == textures + 1);
    CHECK(gs_lift_entries() == entries);
    CHECK(gs_lift_lifts == lifts + 1);
    CHECK(gs_lift_hits >= hits + 6);
    // The same texels under another base register once.
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 32; ++x)
            gs_px_write(PSMT8, 0x2000, 2, x, y, gs_px_read(PSMT8, kTexture, 2, x, y));
    uint64_t t0 = tex0(0x2000, 2, PSMT8, 5, 4) | uint64_t(kPalette) << 37 | 1ull << 61;
    reg(R_TEX0_1, t0);
    CHECK(gs_lift_handle(0, 0) == first);
    CHECK(renderer::texture_count() == textures + 1);
    CHECK(gs_lift_entries() == entries + 1);
}

static void upload_block(uint32_t base_word) {
    reg(R_BITBLTBUF, uint64_t(kTexture) << 32 | 1ull << 48);
    reg(R_TRXPOS, 0);
    reg(R_TRXREG, 8 | 8ull << 32);
    reg(R_TRXDIR, 0);
    std::array<uint32_t, 68> packet{};
    packet[0] = 0x8010;
    packet[1] = 2u << 26;
    for (int i = 0; i < 64; ++i)
        packet[4 + i] = base_word + i;
    gif_write(reinterpret_cast<const uint8_t *>(packet.data()), 17, 3);
    dfs::gs::drain();
}

// Every kind of write to the pages or the CLUT moves the lift to the new content.
static void invalidation() {
    target();
    reg(R_TEX0_1, tex0(kTexture, 1, PSMCT32, 3, 3));
    upload_block(0x80000000u);
    const uint32_t original = gs_lift_handle(0, 0);
    CHECK(original != renderer::kNoTexture);
    CHECK(gs_lift_handle(0, 0) == original);
    const uint64_t lifts = gs_lift_lifts;
    // an image transfer through BITBLTBUF and HWREG
    upload_block(0x81000000u);
    const uint32_t uploaded = gs_lift_handle(0, 0);
    CHECK(uploaded != original && uploaded != renderer::kNoTexture);
    CHECK(renderer::texture(uploaded)->texels[0] == gs_px_read(PSMCT32, kTexture, 1, 0, 0));
    // a single pixel write
    gs_px_write(PSMCT32, kTexture, 1, 2, 2, 0x12345678);
    const uint32_t patched = gs_lift_handle(0, 0);
    CHECK(patched != uploaded);
    CHECK(renderer::texture(patched)->texels[2 * 8 + 2] == 0x12345678);
    // a local to local move
    reg(R_BITBLTBUF, uint64_t(kTexture) | 1ull << 16 | uint64_t(kTexture + 64) << 32 | 1ull << 48);
    reg(R_TRXPOS, 0);
    reg(R_TRXREG, 8 | 8ull << 32);
    reg(R_TRXDIR, 2);
    reg(R_TEX0_1, tex0(kTexture + 64, 1, PSMCT32, 3, 3));
    CHECK(gs_lift_handle(0, 0) == patched);
    // writing the old content back finds the old handle, one registration
    const size_t textures = renderer::texture_count();
    reg(R_TEX0_1, tex0(kTexture, 1, PSMCT32, 3, 3));
    upload_block(0x80000000u);
    CHECK(gs_lift_handle(0, 0) == original);
    CHECK(renderer::texture_count() == textures);
    CHECK(gs_lift_lifts >= lifts + 3);
    // a rewritten CLUT lifts a new texture even with the pages untouched
    const Format f = {PSMT8, PSMCT32, false, "T8"};
    const uint64_t t0 = setup_case(f, 0, true);
    const uint32_t before = gs_lift_handle(0, 0);
    const uint32_t index = gs_px_read(PSMT8, kTexture, 2, 0, 0);
    const int j = (index & 0xE7) | ((index & 0x10) >> 1) | ((index & 8) << 1);
    gs_px_write(PSMCT32, kPalette, 1, j & 15, j >> 4,
                ~gs_px_read(PSMCT32, kPalette, 1, j & 15, j >> 4));
    reg(R_TEX0_1, t0);
    const uint32_t after = gs_lift_handle(0, 0);
    CHECK(after != before && after != renderer::kNoTexture);
    bool same = true;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 32; ++x)
            same &=
                renderer::texture(after)->texels[size_t(y) * 32 + x] == gs_guest_texel(0, 0, x, y);
    CHECK(same);
    // a registry clear kills handles, the cache lifts again
    renderer::registry_clear();
    const uint32_t reborn = gs_lift_handle(0, 0);
    CHECK(reborn != renderer::kNoTexture && renderer::texture(reborn));
    CHECK(renderer::texture_count() == 1);
}

// A buffer drawn into and then sampled: each pass shows what the buffer holds then.
static void render_to_texture() {
    target();
    constexpr int target_page = 8, bp = target_page * 32;
    // the display buffer is page 0, the texture is a 64 by 32 buffer on page 8
    auto set_frame = [&](int page) {
        reg(R_FRAME_1, uint64_t(page) | 1ull << 16 | uint64_t(PSMCT32) << 24);
    };
    auto fill_buffer = [&](uint32_t rgba) {
        set_frame(target_page);
        reg(R_PRIM, 6);
        reg(R_RGBAQ, rgba);
        vertex(0, 0);
        vertex(64, 32);
    };
    auto show = [&]() {
        reg(R_FRAME_1, 2ull << 16 | uint64_t(PSMCT32) << 24);
        reg(R_TEX0_1, tex0(bp, 1, PSMCT32, 6, 5));
        reg(R_TEX1_1, 0);
        sprite(64, 32, 64, 32);
    };
    fill_buffer(0x80102030);
    show();
    CHECK(gs_px_read(PSMCT32, 0, 2, 5, 5) == 0x80102030);
    const uint32_t first = gs_lift_handle(0, 0);
    fill_buffer(0x80AABBCC);
    show();
    CHECK(gs_px_read(PSMCT32, 0, 2, 5, 5) == 0x80AABBCC);
    const uint32_t second = gs_lift_handle(0, 0);
    CHECK(first != second);
    // drawing to a buffer that is the texture reads the guest way, with no stale or torn lift
    reg(R_TEX0_1, tex0(bp, 1, PSMCT32, 6, 5));
    set_frame(target_page);
    auto read_buffer = [&] {
        std::vector<uint32_t> px;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x)
                px.push_back(gs_px_read(PSMCT32, bp, 1, x, y));
        return px;
    };
    auto shifted_copy = [&] {
        reg(R_PRIM, 6 | kTextured);
        vertex(0, 0, 1, 0);
        vertex(64, 32, 65, 32);
    };
    fill(PSMCT32, bp, 1, 64, 32);
    const std::vector<uint32_t> start = read_buffer();
    gs_lift_enabled = false;
    shifted_copy();
    const std::vector<uint32_t> guest = read_buffer();
    for (int i = 0; i < 64 * 32; ++i)
        gs_px_write(PSMCT32, bp, 1, i % 64, i / 64, start[i]);
    gs_lift_enabled = true;
    shifted_copy();
    CHECK(read_buffer() == guest);
    CHECK(guest != start);
    // a render that rewrites the texture pages many times keeps parity with the guest path
    for (int i = 0; i < 4; ++i) {
        fill_buffer(0x80000000u | rnd());
        show();
        const uint32_t expected = gs_px_read(PSMCT32, bp, 1, 9, 9);
        CHECK(gs_px_read(PSMCT32, 0, 2, 9, 9) == expected);
    }
}

// No fixed count: many distinct textures keep their own handle and entry.
static void unlimited_growth() {
    target();
    renderer::registry_clear();
    constexpr int count = 6000;
    const size_t entries = gs_lift_entries();
    std::set<uint32_t> handles;
    // Blocks of one page share a stamp, so write every texel before lifting any.
    for (int i = 0; i < count; ++i)
        gs_px_write(PSMCT32, i, 1, 0, 0, 0x01000000u | uint32_t(i));
    for (int i = 0; i < count; ++i) {
        reg(R_TEX0_1, tex0(i, 1, PSMCT32, 0, 0));
        const uint32_t handle = gs_lift_handle(0, 0);
        handles.insert(handle);
        const renderer::Texture *t = renderer::texture(handle);
        CHECK(t && t->texels.size() == 1 && t->texels[0] == (0x01000000u | uint32_t(i)));
    }
    CHECK(handles.size() == size_t(count));
    CHECK(renderer::texture_count() == size_t(count));
    CHECK(gs_lift_entries() >= entries + size_t(count) - 1);
    // all of them are still found, with no new registration
    const uint64_t lifts = gs_lift_lifts;
    for (int i = 0; i < count; i += 7) {
        reg(R_TEX0_1, tex0(i, 1, PSMCT32, 0, 0));
        CHECK(handles.count(gs_lift_handle(0, 0)) == 1);
    }
    CHECK(gs_lift_lifts == lifts);
    CHECK(renderer::texture_count() == size_t(count));
}

int main() {
    gs_init();
    texel_parity();
    draw_parity();
    blended_sprite_parity();
    lifted_triangle_parity(false);
    lifted_triangle_parity(true);
    mip_levels();
    cache_reuse();
    invalidation();
    render_to_texture();
    unlimited_growth();
    std::printf("GS texel lift tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
