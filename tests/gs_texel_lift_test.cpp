// SPDX-License-Identifier: GPL-3.0-or-later
// The texel lift: guest textures and CLUTs decoded once from GS memory into linear native records.
// Proves exact parity with the guest decoder for every texture format and CLUT layout, one native
// handle across repeated draws, invalidation by every kind of VRAM write and CLUT update, the hand
// over of pages a GPU target owns, and a cache with no fixed count. The renderer bridge records the
// draws and a recording device serves what it queues.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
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
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "shim.h"
#include "sys/sys_gpu.h"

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
namespace sys = dfs::sys;

namespace {
// The device the cases replay on. It serves readbacks with zeros and answers the wait hook, so a
// transfer that reads target pages cannot deadlock the raster thread against the test thread.
dfs::test::FakeGpu g_device;

/** The wait hook of the producer: replays whatever the bridge queued. */
void serve_device() {
    sys::gpu_service(g_device.api());
}

void reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
    dfs::gs::drain();
}

uint32_t rng_state = 12345;
uint32_t rnd() {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state ^ (rng_state >> 15);
}

constexpr int kTexture = 0x1000, kPalette = 0x1800;
constexpr int kTextured = (1 << 4) | (1 << 8); // TME and FST

void target(int psm = PSMCT32) {
    dfs::gs::drain();
    renderer::gs_gpu_reset();
    sys::gpu_service(g_device.api());
    std::memset(gs_reg, 0, sizeof gs_reg);
    std::memset(gs_vram, 0, 4 * 1024 * 1024);
    gs_vram_mark_all();
    reg(R_FRAME_1, 2ull << 16 | uint64_t(psm) << 24);
    reg(R_ZBUF_1, 0x40 | 1ull << 32);
    reg(R_COLCLAMP, 1);
    reg(R_SCISSOR_1, 127ull << 16 | 127ull << 48);
}

uint64_t tex0(int bp, int bw, int psm, int tw, int th, bool decal = true) {
    return uint64_t(bp) | uint64_t(bw) << 14 | uint64_t(psm) << 20 | uint64_t(tw) << 26 |
           uint64_t(th) << 30 | 1ull << 34 | (decal ? 1ull << 35 : 0);
}

void vertex(int x, int y, int u = 0, int v = 0) {
    reg(R_UV, uint64_t(u * 16) | uint64_t(v * 16) << 16);
    reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16);
}

void sprite(int w, int h, int tw, int th) {
    reg(R_PRIM, 6 | kTextured);
    vertex(0, 0);
    vertex(w, h, tw, th);
}

void fill(int psm, int bp, int bw, int w, int h) {
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            gs_px_write({psm, uint32_t(bp), uint32_t(bw)}, x, y, rnd());
}

struct Format {
    int psm, cpsm;
    bool csm2;
    const char *name;
};

// Every texture format, and each indexed one under every CLUT pixel format in CSM1 and CSM2.
std::vector<Format> formats() {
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

uint64_t setup_case(const Format &f, int csa, bool decal) {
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
void texel_parity() {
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

// Mip levels lift one handle each and match the guest decoder.
void mip_levels() {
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
void cache_reuse() {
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
            gs_px_write({PSMT8, 0x2000, 2}, x, y, gs_px_read(PSMT8, kTexture, 2, x, y));
    uint64_t t0 = tex0(0x2000, 2, PSMT8, 5, 4) | uint64_t(kPalette) << 37 | 1ull << 61;
    reg(R_TEX0_1, t0);
    CHECK(gs_lift_handle(0, 0) == first);
    CHECK(renderer::texture_count() == textures + 1);
    CHECK(gs_lift_entries() == entries + 1);
}

// The draws of a texture reach the bridge with the one lift: it uploads once however many draws
// sample it, and a CLUT change is a new texture that uploads again.
void draws_share_one_upload() {
    const Format f = {PSMT8, PSMCT32, false, "T8"};
    const uint64_t t0 = setup_case(f, 0, true);
    for (int i = 0; i < 3; ++i)
        sprite(64, 32, 32, 16);
    CHECK(renderer::gs_gpu_counters().texture_uploads == 1);
    CHECK(renderer::gs_gpu_counters().unsupported_texture == 0);
    const uint32_t index = gs_px_read(PSMT8, kTexture, 2, 0, 0);
    const int j = (index & 0xE7) | ((index & 0x10) >> 1) | ((index & 8) << 1);
    gs_px_write({PSMCT32, kPalette, 1}, j & 15, j >> 4,
                ~gs_px_read(PSMCT32, kPalette, 1, j & 15, j >> 4));
    reg(R_TEX0_1, t0);
    sprite(64, 32, 32, 16);
    CHECK(renderer::gs_gpu_counters().texture_uploads == 2);
}

void upload_block(uint32_t base_word, int bp = kTexture) {
    reg(R_BITBLTBUF, uint64_t(bp) << 32 | 1ull << 48);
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
void invalidation() {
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
    gs_px_write({PSMCT32, kTexture, 1}, 2, 2, 0x12345678);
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
    gs_px_write({PSMCT32, kPalette, 1}, j & 15, j >> 4,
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

// A buffer drawn into and then sampled: the texture pages belong to the target, so nothing lifts
// and the bridge copies the target for the draw, again only when the target changed.
void render_to_texture() {
    target();
    constexpr int target_page = 8, bp = target_page * 32;
    // the display buffer is page 2 wide, the texture is a 64 by 32 buffer on page 8
    auto fill_buffer = [&](uint32_t rgba) {
        reg(R_FRAME_1, uint64_t(target_page) | 1ull << 16 | uint64_t(PSMCT32) << 24);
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
    const uint64_t copies = renderer::gs_gpu_counters().target_copies;
    show();
    CHECK(gs_lift_handle(0, 0) == renderer::kNoTexture);
    CHECK(renderer::gs_gpu_counters().target_copies == copies + 1);
    show();
    CHECK(renderer::gs_gpu_counters().target_copies == copies + 1);
    fill_buffer(0x80AABBCC);
    show();
    CHECK(renderer::gs_gpu_counters().target_copies == copies + 2);
    CHECK(renderer::gs_gpu_counters().unsupported_texture == 0);
    CHECK(renderer::gs_gpu_counters().texture_uploads == 0);
}

// An image move into the pages of a target uploads into it, and a move out of them reads the target
// back while the producer waiting on the drain serves the device.
void transfers_through_the_target() {
    target();
    constexpr int target_page = 8, bp = target_page * 32;
    reg(R_FRAME_1, uint64_t(target_page) | 1ull << 16 | uint64_t(PSMCT32) << 24);
    reg(R_PRIM, 6);
    reg(R_RGBAQ, 0x80102030);
    vertex(0, 0);
    vertex(64, 32);
    const renderer::GsGpuCounters before = renderer::gs_gpu_counters();
    upload_block(0x80000000u, bp);
    CHECK(renderer::gs_gpu_counters().target_uploads == before.target_uploads + 1);
    reg(R_BITBLTBUF, uint64_t(bp) | 1ull << 16);
    reg(R_TRXPOS, 0);
    reg(R_TRXREG, 8 | 8ull << 32);
    reg(R_TRXDIR, 1);
    CHECK(renderer::gs_gpu_counters().readbacks == before.readbacks + 1);
    // Pages no target owns neither upload nor read back.
    const renderer::GsGpuCounters mid = renderer::gs_gpu_counters();
    upload_block(0x80000000u, kTexture);
    reg(R_BITBLTBUF, uint64_t(kTexture) | 1ull << 16);
    reg(R_TRXDIR, 1);
    CHECK(renderer::gs_gpu_counters().target_uploads == mid.target_uploads);
    CHECK(renderer::gs_gpu_counters().readbacks == mid.readbacks);
}

// No fixed count: many distinct textures keep their own handle and entry.
void unlimited_growth() {
    target();
    renderer::registry_clear();
    constexpr int count = 4500;
    const size_t entries = gs_lift_entries();
    std::set<uint32_t> handles;
    // Blocks of one page share a stamp, so write every texel before lifting any.
    for (int i = 0; i < count; ++i)
        gs_px_write({PSMCT32, uint32_t(i), 1}, 0, 0, 0x01000000u | uint32_t(i));
    // Each TEX0 goes straight into its register while the raster thread is idle. A CT32 texture
    // loads no CLUT, and a hand over to that thread for every texture does not fit the CPU budget.
    for (int i = 0; i < count; ++i) {
        gs_reg[R_TEX0_1] = tex0(i, 1, PSMCT32, 0, 0);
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
        gs_reg[R_TEX0_1] = tex0(i, 1, PSMCT32, 0, 0);
        CHECK(handles.count(gs_lift_handle(0, 0)) == 1);
    }
    CHECK(gs_lift_lifts == lifts);
    CHECK(renderer::texture_count() == size_t(count));
}

int test_main(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    sys::set_gpu_wait_hook(serve_device);
    gs_init();
    cases.run("texel_parity", texel_parity);
    cases.run("mip_levels", mip_levels);
    cases.run("cache_reuse", cache_reuse);
    cases.run("draws_share_one_upload", draws_share_one_upload);
    cases.run("invalidation", invalidation);
    cases.run("render_to_texture", render_to_texture);
    cases.run("transfers_through_the_target", transfers_through_the_target);
    cases.run_heavy("unlimited_growth", unlimited_growth);
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
