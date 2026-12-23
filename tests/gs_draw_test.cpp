// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

#include "gs/gs_queue.h"
#include "gs/gs_state.h"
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

static void reg(int id, uint64_t value) {
    const uint64_t packet[] = {1ull << 60 | 0x8001, 0xE, value, static_cast<uint64_t>(id)};
    gif_write(reinterpret_cast<const uint8_t *>(packet), 2, 3);
    dfs::gs::drain();
}

static uint32_t hash_pixel(uint32_t hash, uint32_t pixel) {
    return (hash ^ pixel) * 16777619u;
}

static void layouts() {
    // Reference fingerprints calculated from the independent PCSX2 GSTables.cpp
    // page/block/column tables. Walk two pages on each axis with a six-unit
    // stride and an unaligned base near the end of VRAM.
    struct Layout {
        int psm, width, height;
        uint32_t hash;
    };
    constexpr Layout cases[] = {
        {PSMCT32, 64, 32, 0x9f56bdc5u}, {PSMCT24, 64, 32, 0x3656bdc5u},
        {PSMCT16, 64, 64, 0x11f6d7e8u}, {PSMCT16S, 64, 64, 0xeb4f0974u},
        {PSMT8, 128, 64, 0x3f65085au},  {PSMT8H, 64, 32, 0xc3e2c292u},
        {PSMT4, 128, 128, 0xc7bd8b4cu}, {PSMT4HL, 64, 32, 0xf285ab82u},
        {PSMT4HH, 64, 32, 0x810e2bdcu}, {PSMZ32, 64, 32, 0x25777dc5u},
        {PSMZ24, 64, 32, 0x1a777dc5u},  {PSMZ16, 64, 64, 0x2386db70u},
        {PSMZ16S, 64, 64, 0x1e5340acu},
    };
    for (uint32_t i = 0; i < (1u << 20); ++i)
        gs_vram[i] = ((i ^ 0x591ac73du) * 0x9e3779b9u) ^ (i * i);
    for (const auto &layout : cases) {
        uint32_t hash = 2166136261u;
        for (int y = 0; y < 2 * layout.height; ++y)
            for (int x = 0; x < 2 * layout.width; ++x)
                hash = hash_pixel(hash, gs_px_read(layout.psm, 16371, 6, x, y));
        if (hash != layout.hash)
            std::fprintf(stderr, "PSM %02x hash %08x\n", layout.psm, hash);
        CHECK(hash == layout.hash);
    }

    gs_vram[0] = 0x56341298;
    gs_px_write(PSMCT24, 0, 1, 0, 0, 0xabcdef);
    CHECK(gs_vram[0] == 0x56abcdef);
    gs_px_write(PSMT4HL, 0, 1, 0, 0, 0x1a);
    gs_px_write(PSMT4HH, 0, 1, 0, 0, 0x27);
    CHECK(gs_vram[0] == 0x7aabcdef);
    gs_px_write(PSMT8H, 0, 1, 0, 0, 0x29b);
    CHECK(gs_vram[0] == 0x9babcdef);
    gs_px_write(PSMCT16, 0, 1, 8, 0, 0x4321);
    CHECK(gs_vram[0] == 0x4321cdef);
    gs_px_write(PSMT8, 0, 2, 8, 0, 0x56);
    gs_px_write(PSMT4, 0, 2, 8, 0, 0x7);
    CHECK(gs_vram[0] == 0x4356c7ef);
    gs_vram[25 * 64] = 0xaa000000;
    gs_px_write(PSMZ24, 1, 1, 0, 0, 0x654321);
    CHECK(gs_vram[25 * 64] == 0xaa654321);
}

static void target(int psm = PSMCT32) {
    std::memset(gs_reg, 0, sizeof gs_reg);
    std::memset(gs_vram, 0, 4 * 1024 * 1024);
    gs_vram_mark_all();
    reg(R_FRAME_1, 2ull << 16 | uint64_t(psm) << 24);
    reg(R_ZBUF_1, 0x40 | 1ull << 32);
    reg(R_COLCLAMP, 1);
    reg(R_SCISSOR_1, 127ull << 16 | 127ull << 48);
}

static void vertex(int x, int y, int u = 0, int v = 0, uint32_t z = 0) {
    reg(R_UV, uint64_t(u * 16) | uint64_t(v * 16) << 16);
    reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16 | uint64_t(z) << 32);
}

static void sprite(int x, int y, int w, int h, int u, int v, int opts) {
    reg(R_PRIM, 6 | opts);
    vertex(x, y);
    vertex(x + w, y + h, u, v);
}

static uint64_t tex0(int bp, int psm, int tw, int th) {
    return uint64_t(bp) | 2ull << 14 | uint64_t(psm) << 20 | uint64_t(tw) << 26 |
           uint64_t(th) << 30 | 1ull << 34 | 1ull << 35;
}

static void transfer_and_sample() {
    target();
    constexpr uint64_t texture = 0x1000, palette = 0x1800;
    constexpr int textured_uv = (1 << 4) | (1 << 8);
    reg(R_BITBLTBUF, texture << 32 | 1ull << 48);
    reg(R_TRXREG, 8 | 8ull << 32);
    reg(R_TRXDIR, 0);
    // Fill one PSMCT32 block through an IMAGE packet. Its first two columns
    // expose different byte and nibble lanes when read as indexed textures.
    std::array<uint32_t, 68> packet{};
    packet[0] = 0x8010;
    packet[1] = 2u << 26;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            packet[4 + y * 8 + x] = 0x76543210u + 0x01010101u * (x + y);
    gif_write(reinterpret_cast<const uint8_t *>(packet.data()), 17, 3);
    dfs::gs::drain();
    CHECK(gs_px_read(PSMCT16, texture, 1, 0, 0) == 0x3210);
    CHECK(gs_px_read(PSMCT16S, texture, 1, 8, 0) == 0x7654);
    CHECK(gs_px_read(PSMCT24, texture, 1, 0, 0) == 0x543210);
    for (int i = 0; i < 256; ++i) {
        int j = (i & 0xe7) | ((i & 0x10) >> 1) | ((i & 8) << 1);
        gs_px_write(PSMCT32, palette, 1, j % 16, j / 16, 0x80000000u | i);
    }
    reg(R_TEX0_1, tex0(texture, PSMT8, 4, 4) | palette << 37 | 1ull << 61);
    sprite(0, 0, 16, 16, 16, 16, textured_uv);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0x80000010);
    CHECK(gs_px_read(PSMCT32, 0, 2, 8, 0) == 0x80000054);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 2) == 0x80000036);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 4) == 0x80000016);

    for (int i = 0; i < 16; ++i)
        gs_px_write(PSMCT32, palette, 1, i % 8, i / 8, 0x80001000u | i);
    reg(R_TEX0_1, tex0(texture, PSMT4, 5, 4) | palette << 37 | 1ull << 61);
    sprite(0, 0, 32, 16, 32, 16, textured_uv);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0x80001000);
    CHECK(gs_px_read(PSMCT32, 0, 2, 8, 0) == 0x80001002);
    CHECK(gs_px_read(PSMCT32, 0, 2, 16, 0) == 0x80001004);
    CHECK(gs_px_read(PSMCT32, 0, 2, 24, 0) == 0x80001006);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 2) == 0x80001001);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 4) == 0x80001006);

    // The high formats transfer packed indexes but update only the high lane.
    for (int psm : {PSMT8H, PSMT4HL, PSMT4HH}) {
        gs_px_write(PSMCT32, texture, 1, 0, 0, 0x56123456);
        reg(R_BITBLTBUF, texture << 32 | 1ull << 48 | uint64_t(psm) << 56);
        reg(R_TRXREG, 1 | 1ull << 32);
        reg(R_TRXDIR, 0);
        reg(R_HWREG, 0x3b);
        const uint32_t expected = psm == PSMT8H    ? 0x3b123456
                                  : psm == PSMT4HL ? 0x5b123456
                                                   : 0xb6123456;
        CHECK(gs_px_read(PSMCT32, texture, 1, 0, 0) == expected);
        reg(R_BITBLTBUF, texture | 1ull << 16 | uint64_t(psm) << 24);
        reg(R_TRXDIR, 1);
        uint8_t index = 0;
        CHECK(gs_read_fifo(&index, 1) == 1);
        CHECK(index == (psm == PSMT8H ? 0x3b : 0x0b));
    }
}

static void clut_16bit() {
    target();
    constexpr int texture = 0x1000, palette = 0x1800;
    constexpr int textured_uv = (1 << 4) | (1 << 8);
    const uint64_t indexed = tex0(texture, PSMT4, 0, 0) | uint64_t(palette) << 37 |
                             uint64_t(PSMCT16S) << 51 | 5ull << 56 | 1ull << 61;
    gs_px_write(PSMT4, texture, 2, 0, 0, 9);
    gs_px_write(PSMCT16S, palette, 1, 1, 1, 0x8000);
    reg(R_TEXA, 0x20 | 1 << 15 | 0x70ull << 32);
    reg(R_TEX0_1, indexed);
    sprite(0, 0, 1, 1, 0, 0, textured_uv);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0x70000000);
    gs_px_write(PSMCT16S, palette, 3, 89, 65, 0x001f);
    reg(R_TEXCLUT, 3 | 5 << 6 | 65 << 12);
    reg(R_TEX0_1, indexed | 1ull << 55);
    sprite(0, 0, 1, 1, 0, 0, textured_uv);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0x200000ff);
}

static void dither() {
    constexpr int matrix[4][4] = {{-4, 1, -2, 3}, {2, -3, 0, -1}, {-2, 3, -4, 1}, {0, -1, 2, -3}};
    for (int psm : {PSMCT16, PSMCT16S, PSMCT32}) {
        target(psm);
        uint64_t dimx = 0;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                dimx |= uint64_t((matrix[y][x] & 7) | 8) << ((4 * y + x) * 4);
        reg(R_DIMX, dimx);
        reg(R_RGBAQ, 0x80ff0008);
        sprite(0, 0, 4, 4, 0, 0, 0);
        CHECK(gs_px_read(psm, 0, 2, 0, 0) == (psm == PSMCT32 ? 0x80ff0008u : 0xfc01u));
        reg(R_DTHE, 1);
        sprite(0, 0, 4, 4, 0, 0, 0);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                CHECK(gs_px_read(psm, 0, 2, x, y) ==
                      (psm == PSMCT32 ? 0x80ff0008u : 0xfc00u | unsigned(matrix[y][x] >= 0)));
    }
    target(PSMCT16);
    reg(R_DTHE, 1);
    reg(R_DIMX, 4); // -4 at the first pixel
    reg(R_RGBAQ, 0x80000001);
    sprite(0, 0, 1, 1, 0, 0, 0);
    CHECK(gs_px_read(PSMCT16, 0, 2, 0, 0) == 0x8000);
    reg(R_COLCLAMP, 0);
    sprite(0, 0, 1, 1, 0, 0, 0);
    CHECK(gs_px_read(PSMCT16, 0, 2, 0, 0) == 0xffff);
}

static void mipmaps() {
    target();
    constexpr int texture = 0x1000;
    for (int i = 0; i < 7; ++i)
        gs_px_write(PSMCT32, texture + i, 1, 0, 0, 0x80000000u | (i * 16));
    reg(R_TEX0_1, tex0(texture, PSMCT32, 0, 0));
    auto mip = [](int base) {
        return uint64_t(base | 1 << 14) | uint64_t((base + 1) | 1 << 14) << 20 |
               uint64_t((base + 2) | 1 << 14) << 40;
    };
    reg(R_MIPTBP1_1, mip(texture + 1));
    reg(R_MIPTBP2_1, mip(texture + 4));
    const auto draw = [](uint64_t tex1, int expected) {
        reg(R_TEX1_1, tex1);
        sprite(0, 0, 1, 1, 0, 0, (1 << 8) | (1 << 4));
        CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == (0x80000000u | expected));
    };
    constexpr uint64_t nearest = 1 | 6 << 2 | 2 << 6;
    draw(nearest | 24ull << 32, 32);          // K = 1.5, rounded to 2
    draw(nearest | 64ull << 32, 64);          // Level 4 from MIPTBP2
    draw(nearest | 0x7ffull << 32, 96);       // Cap at MXL
    draw(nearest | 0xff0ull << 32, 0);        // K = -1
    draw(nearest | 1 << 6 | 24ull << 32, 24); // Trilinear level blend
    draw(nearest | 3 << 6 | 96ull << 32, 96); // Last level with interpolation enabled
    reg(R_TEX1_1, (nearest & ~1ull) | 1 << 19);
    reg(R_RGBAQ, uint64_t(std::bit_cast<uint32_t>(0.25f)) << 32);
    reg(R_ST, 0);
    sprite(0, 0, 1, 1, 0, 0, 1 << 4); // LOD = -2 * log2(Q) = 4
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0x80000040);
    reg(R_TEX1_1, 1 << 9);
    reg(R_TEX0_1, tex0(texture, PSMCT32, 5, 2));
    CHECK(gs_reg[R_MIPTBP1_1] ==
          (uint64_t((texture + 16) | 1 << 14) | uint64_t((texture + 20) | 1 << 14) << 20 |
           uint64_t((texture + 21) | 1 << 14) << 40));

    reg(R_TEX1_1, 1 | 1 << 2 | 4 << 6 | 16ull << 32);
    reg(R_TEX0_1, tex0(texture, PSMCT32, 2, 2));
    reg(R_MIPTBP1_1, mip(texture + 1));
    gs_px_write(PSMCT32, texture + 1, 1, 0, 0, 0x80000000);
    gs_px_write(PSMCT32, texture + 1, 1, 1, 0, 0x80000020);
    gs_px_write(PSMCT32, texture + 1, 1, 0, 1, 0x80000040);
    gs_px_write(PSMCT32, texture + 1, 1, 1, 1, 0x80000060);
    sprite(0, 0, 1, 1, 4, 4, (1 << 8) | (1 << 4));
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0x80000030);
}

static void pixel_pipeline() {
    target();
    reg(R_SCISSOR_1, 1 | 2ull << 16 | 1ull << 32 | 2ull << 48);
    reg(R_ZBUF_1, 0x40);
    reg(R_FOGCOL, 0x332211);
    reg(R_FOG, 0);
    reg(R_RGBAQ, 0x80445566);
    reg(R_TEST_1, 1 << 16 | 3 << 17);
    reg(R_PRIM, 6 | 1 << 5);
    vertex(0, 0);
    vertex(4, 4, 0, 0, 10);
    CHECK(gs_px_read(PSMCT32, 0, 2, 1, 1) == 0x80332211);
    CHECK(gs_px_read(PSMCT32, 0, 2, 0, 0) == 0);
    CHECK(gs_px_read(PSMZ32, 0x800, 2, 2, 2) == 10);
    reg(R_RGBAQ, 0x80ffffff);
    reg(R_PRIM, 6);
    vertex(0, 0);
    vertex(4, 4, 0, 0, 9);
    CHECK(gs_px_read(PSMCT32, 0, 2, 2, 2) == 0x80332211);
    reg(R_TEST_1, 1 | 6 << 1 | 128 << 4);
    sprite(0, 0, 4, 4, 0, 0, 0);
    CHECK(gs_px_read(PSMCT32, 0, 2, 1, 1) == 0x80332211);

    target(PSMCT16);
    gs_px_write(PSMCT16, 0, 2, 0, 0, 0x8000);
    reg(R_TEST_1, 1 | 3 << 12); // Alpha rejects, write RGB only
    reg(R_RGBAQ, 0x000000ff);
    sprite(0, 0, 1, 1, 0, 0, 0);
    CHECK(gs_px_read(PSMCT16, 0, 2, 0, 0) == 0x801f);
}

constexpr uint64_t kIndexedTexture = 0x1007, kIndexedPalette = 0x1800;

// Fills the palette and the 8-bit texture the indexed sprite cases sample.
static void indexed_sprite_setup() {
    target();
    for (int i = 0; i < 256; ++i) {
        const int j = (i & 0xe7) | ((i & 0x10) >> 1) | ((i & 8) << 1);
        gs_px_write(PSMCT32, kIndexedPalette, 1, j % 16, j / 16, 0x80000000u | i);
    }
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x)
            gs_px_write(PSMT8, kIndexedTexture, 4, x, y, (x * 37 + y * 13) & 255);
}

static void indexed_sprite_sample() {
    constexpr uint64_t texture = kIndexedTexture, palette = kIndexedPalette;
    indexed_sprite_setup();

    // Each output pixel samples the center of four texels, across page and column swaps.
    reg(R_TEX0_1,
        (tex0(texture, PSMT8, 8, 8) & ~(63ull << 14)) | 4ull << 14 | palette << 37 | 1ull << 61);
    reg(R_TEX1_1, 1 << 5 | 1 << 6);
    sprite(0, 0, 128, 128, 256, 256, 1 << 8 | 1 << 4);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            unsigned sum = 0;
            for (int i = 0; i < 4; ++i)
                sum += gs_px_read(PSMT8, texture, 4, 2 * x + i % 2, 2 * y + i / 2);
            CHECK(gs_px_read(PSMCT32, 0, 2, x, y) == (0x80000000u | sum / 4));
        }
}

// Compares one observed blend equation with the general pipeline. An always-passing alpha test
// forces the latter without changing the output.
static void indexed_sprite_blend(int mode) {
    constexpr uint64_t texture = kIndexedTexture, palette = kIndexedPalette;
    indexed_sprite_setup();
    reg(R_TEX1_1, 1 << 5 | 1 << 6);
    reg(R_FRAME_1, 2ull << 16 | uint64_t(PSMCT16) << 24);
    reg(R_TEX0_1, texture | 4ull << 14 | uint64_t(PSMT8) << 20 | 8ull << 26 | 8ull << 30 |
                      1ull << 34 | palette << 37 | 1ull << 61);
    reg(R_RGBAQ, 0xa0c180ff);
    reg(R_DIMX, 0x1234567012345670ull);
    reg(R_ALPHA_1, mode);
    for (int clamp : {0, 1}) {
        reg(R_COLCLAMP, clamp);
        reg(R_DTHE, clamp);
        reg(R_FBA_1, clamp);
        auto draw = [](uint64_t test) {
            for (int y = 0; y < 128; ++y)
                for (int x = 0; x < 128; ++x)
                    gs_px_write(PSMCT16, 0, 2, x, y, 137 * x + 379 * y);
            reg(R_TEST_1, test);
            sprite(0, 0, 128, 128, 256, 256, 0x150);
        };
        draw(0x31003);
        std::vector<uint32_t> reference(gs_vram, gs_vram + 128 * 128 / 2);
        draw(0x30000);
        CHECK(std::equal(reference.begin(), reference.end(), gs_vram));
    }
}

// Point primitives use the general sampler and shader. Feed the exact UV
// centers of the sprite in raster order, including reads of earlier writes.
static void sprite_equivalence() {
    struct Case {
        int texture, frame, du, dv, wrap, blend;
        bool linear, decal, overlap;
        uint32_t test;
    };
    constexpr Case cases[] = {
        {PSMT8, PSMCT16, 16, 16, 0, 0x44, true, false, false, 0x3000d | 96 << 4},
        {PSMT8, PSMCT16, 24, 16, 1, 0x48, true, true, false, 0},
        {PSMT4, PSMCT32, 16, 24, 2, 0, true, true, false, 0},
        {PSMT4, PSMCT16, 24, 24, 3, 0x44, false, false, false, 0},
        {PSMT4, PSMCT16, 32, 32, 0, 0, true, false, false, 0},
        {PSMCT32, PSMCT32, 16, 16, 0, 0, false, true, true, 0},
        {PSMCT16, PSMCT16, 24, 24, 0, 0x48, true, false, true, 0},
        {PSMCT16, PSMCT32, 16, 16, 0, 0, false, true, false, 0},
        {PSMCT32, PSMCT16S, 24, 24, 1, 0x44, true, true, false, 0x54000},
        {-1, PSMCT16, 0, 0, 0, 0, false, false, false, 0},
        {-1, PSMCT16, 0, 0, 0, 0x44, false, false, false, 0},
        {-1, PSMCT16, 0, 0, 0, 0x44, false, true, false, 0},
        {-1, PSMCT16, 0, 0, 0, 0x44, true, true, false, 0},
        {-1, PSMCT16, 0, 0, 0, 0x48, true, false, false, 0},
        {-1, PSMCT32, 0, 0, 0, 0, false, true, false, 0},
        {-1, PSMCT32, 0, 0, 0, 0x44, false, false, false, 0},
        {-1, PSMCT16, 0, 0, 0, 0x88, true, false, false, 0x30000},
    };
    for (auto c : cases) {
        target(c.frame);
        for (unsigned i = 0; i < (1u << 20); ++i)
            gs_vram[i] = i * 0x9e3779b9u;
        gs_vram_mark_all();
        reg(R_SCISSOR_1, 5 | 121ull << 16 | 3ull << 32 | 76ull << 48);
        reg(R_DIMX, 0x4765231047652310ull);
        reg(R_DTHE, c.linear);
        reg(R_FBA_1, c.decal);
        reg(R_COLCLAMP, c.decal);
        reg(R_ALPHA_1, c.blend);
        reg(R_RGBAQ, 0x9ef870db);
        reg(R_TEST_1, c.test);
        reg(R_ZBUF_1, 0x40 | 2ull << 24 | uint64_t(c.texture < 0 && !c.test) << 32);
        if (c.texture >= 0) {
            auto tex = tex0(c.overlap ? 0 : 0x1ffd, c.texture, 7, 7);
            if (!c.decal)
                tex &= ~(1ull << 35);
            if (c.wrap == 3)
                tex &= ~(1ull << 34);
            reg(R_TEXA, 0x3full | 0xd1ull << 32);
            reg(R_TEX0_1, tex | 0x1800ull << 37 | 1ull << 61);
            reg(R_TEX1_1, c.linear ? 0x60 : 0);
            reg(R_CLAMP_1, c.wrap * 5 | 15ull << 4 | 64ull << 14 | 31ull << 24 | 64ull << 34);
        }
        const int flags = (c.texture >= 0 ? 0x110 : 0) | (c.blend ? 0x40 : 0);
        std::vector<uint32_t> initial(gs_vram, gs_vram + (1u << 20));
        reg(R_PRIM, flags);
        // Power-of-two extents keep the sprite's normalized steps exact.
        for (int y = 2; y < 66; ++y)
            for (int x = 2; x < 130; ++x) {
                const unsigned u = (x - 2) * c.du + c.du / 2;
                const unsigned v = (y - 2) * c.dv + c.dv / 2;
                reg(R_UV, u | v << 16);
                reg(R_XYZ2, x * 16 | uint64_t(y * 16) << 16 | 0x7265ull << 32);
            }
        std::vector<uint32_t> expected(gs_vram, gs_vram + initial.size());
        std::copy(initial.begin(), initial.end(), gs_vram);
        reg(R_PRIM, 6 | flags);
        vertex(2, 2);
        vertex(130, 66, 8 * c.du, 4 * c.dv, 0x7265);
        auto mismatch = std::mismatch(expected.begin(), expected.end(), gs_vram);
        if (mismatch.first != expected.end())
            std::fprintf(stderr, "Texture %d frame %d wrap %d word %td expected %08x got %08x\n",
                         c.texture, c.frame, c.wrap, mismatch.first - expected.begin(),
                         *mismatch.first, *mismatch.second);
        CHECK(mismatch.first == expected.end());
    }
}

static void modulated_strip(int palette_format, int frame, bool blend) {
    target(frame);
    for (unsigned i = 0; i < (1u << 20); ++i)
        gs_vram[i] = i * 0x9e3779b9u;
    gs_vram_mark_all();
    reg(R_TEXA, 0x40ull | 0xbfull << 32);
    reg(R_TEX0_1, (tex0(0x1000, PSMT8, 7, 7) & ~(1ull << 35)) | 0x1800ull << 37 |
                      uint64_t(palette_format) << 51 | 1ull << 61);
    reg(R_TEX1_1, 0x60);
    reg(R_CLAMP_1, 5);
    reg(R_ZBUF_1, 0x40 | 2ull << 24);
    reg(R_ALPHA_1, 0x44);
    reg(R_DTHE, 1);
    reg(R_DIMX, 0x0123456701234567ull);
    auto draw = [blend](int test) {
        reg(R_TEST_1, test);
        reg(R_PRIM, blend ? 0x15c : 0x11c);
        reg(R_RGBAQ, 0xf3908742);
        vertex(0, 0, 0, 0, 0x8000);
        vertex(128, 0, 150, 0, 0x7000);
        reg(R_RGBAQ, 0x407283ff);
        vertex(0, 128, 0, 150, 0x9000);
        vertex(128, 128, 150, 150, 0x9500);
    };
    std::vector<uint32_t> initial(gs_vram, gs_vram + (1u << 20));
    draw(0x50003);
    std::vector<uint32_t> expected(gs_vram, gs_vram + initial.size());
    std::copy(initial.begin(), initial.end(), gs_vram);
    draw(0x50000);
    CHECK(std::equal(expected.begin(), expected.end(), gs_vram));
}

static void triangle_depth() {
    for (int format : {PSMZ16, PSMZ16S, PSMZ24, PSMZ32}) {
        target(PSMCT24);
        reg(R_ZBUF_1, 0x40 | uint64_t(format & 15) << 24);
        reg(R_RGBAQ, 0x80543210);
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 128; ++x)
                gs_px_write(format, 0x800, 2, x, y, 90 + (x % 3));
        for (int mode : {3, 2}) {
            reg(R_TEST_1, 1 << 16 | mode << 17);
            reg(R_PRIM, 3);
            vertex(0, 0, 0, 0, 91);
            vertex(128, 0, 0, 0, 91);
            vertex(0, 128, 0, 0, 91);
            for (int y = 0; y < 128; ++y)
                for (int x = 0; x < 128; ++x) {
                    const bool pass = x + y < 127 && x % 3 <= 3 - mode;
                    CHECK(gs_px_read(PSMCT24, 0, 2, x, y) == (pass ? 0x543210u : 0u));
                    CHECK(gs_px_read(format, 0x800, 2, x, y) == (pass ? 91u : 90u + x % 3));
                }
        }
    }
}

static void fractional_triangle() {
    target();
    reg(R_SCISSOR_1, 1 | 4ull << 16 | 2ull << 32 | 4ull << 48);
    reg(R_PRIM, 3);
    reg(R_RGBAQ, 0x80808080);
    reg(R_XYZ2, 8 | 8ull << 16);
    reg(R_XYZ2, 88 | 8ull << 16);
    reg(R_XYZ2, 8 | 88ull << 16);
    for (int y = 0; y < 6; ++y)
        for (int x = 0; x < 6; ++x) {
            const bool covered = x >= 1 && x <= 4 && y >= 2 && y <= 4 && x + y < 5;
            CHECK(gs_px_read(PSMCT32, 0, 2, x, y) == (covered ? 0x80808080u : 0));
        }
}

/** Draws a flat sprite larger than the scissor and a thin triangle in the far corner of a 16 bit
 *  frame of the given size, then checks the covered pixels, the untouched border and the counts. */
static void sized_frame(int width, int height) {
    target(PSMCT16);
    const uint64_t pages = static_cast<uint64_t>((width + 63) / 64);
    reg(R_FRAME_1, pages << 16 | uint64_t(PSMCT16) << 24);
    reg(R_SCISSOR_1, uint64_t(width - 1) << 16 | uint64_t(height - 1) << 48);
    reg(R_RGBAQ, 0x80c08040);
    const uint32_t flat = (0x40u >> 3) | (0x80u >> 3) << 5 | (0xc0u >> 3) << 10 | 1u << 15;
    const auto pixel = [&](int x, int y) {
        return gs_px_read(PSMCT16, 0, static_cast<uint32_t>(pages), x, y);
    };
    const uint64_t before = gs_pixels_drawn;
    sprite(0, 0, width + 5, height + 5, 0, 0, 0);
    CHECK(gs_pixels_drawn - before == static_cast<uint64_t>(width) * static_cast<uint64_t>(height));
    const std::pair<int, int> probes[] = {
        {0, 0}, {width - 1, 0}, {0, height - 1}, {width - 1, height - 1}, {width / 2, height / 2}};
    for (const auto &probe : probes)
        CHECK(pixel(probe.first, probe.second) == flat);
    CHECK(pixel(width, 0) == 0 && pixel(width + 1, height - 1) == 0);

    // A right angle triangle of up to 40 columns at the bottom right corner draws another color.
    const int strip = std::min(40, width / 2);
    reg(R_RGBAQ, 0x80ffffff);
    const uint64_t drawn = gs_pixels_drawn;
    reg(R_PRIM, 3);
    vertex(width - strip, height);
    vertex(width, 0);
    vertex(width, height);
    const uint64_t covered = gs_pixels_drawn - drawn;
    const uint64_t area = static_cast<uint64_t>(strip) * static_cast<uint64_t>(height) / 2;
    const uint64_t slack = static_cast<uint64_t>(height + strip);
    CHECK(covered + slack >= area && covered <= area + slack);
    CHECK(pixel(width - 1, height - 1) == 0xffffu);
    CHECK(pixel(0, 0) == flat && pixel(width - strip - 1, height - 1) == flat);
}

static void raster_workload() {
    target();
    reg(R_ALPHA_1, 0x88);
    reg(R_RGBAQ, 0x40604020);
    sprite(0, 0, 8, 8, 0, 0, 1 << 6);
    CHECK(gs_px_read(PSMCT32, 0, 2, 4, 5) == 0x40302010);
    constexpr int texture = 0x1000;
    gs_px_write(PSMCT32, texture, 2, 0, 0, 0x40706050);
    reg(R_TEX0_1, tex0(texture, PSMCT32, 0, 0));
    constexpr int textured_uv = (1 << 8) | (1 << 4);
    const auto tiles = [](int flags) {
        reg(R_PRIM, 3 | textured_uv | flags);
        vertex(0, 0);
        vertex(128, 0);
        vertex(0, 128);
        reg(R_PRIM, 3 | textured_uv | flags);
        vertex(128, 128);
        vertex(0, 128);
        vertex(128, 0);
    };
    const auto check_frame = [] {
        for (int y = 0; y < 128; ++y)
            for (int x = 0; x < 128; ++x)
                CHECK(gs_px_read(PSMCT32, 0, 2, x, y) == 0x40404040);
    };
    const auto before = gs_pixels_drawn;
    sprite(0, 0, 128, 128, 0, 0, textured_uv);
    // (source - destination) * source alpha / 128 + destination
    gs_px_write(PSMCT32, texture, 2, 0, 0, 0x40102030);
    reg(R_ALPHA_1, 1 << 2 | 1 << 6);
    tiles(1 << 6);
    CHECK(gs_pixels_drawn - before == 2 * 128 * 128);
    check_frame();
    gs_px_write(PSMCT32, texture, 2, 0, 0, 0x40706050);
    tiles(0);
    gs_px_write(PSMCT32, texture, 2, 0, 0, 0x40102030);
    sprite(0, 0, 128, 128, 0, 0, textured_uv | 1 << 6);
    CHECK(gs_pixels_drawn - before == 4 * 128 * 128);
    check_frame();
}

static void modulated_stq_strip(int palette, int frame, bool blend, bool mipmapped,
                                int alpha_mode = 0x44, bool zmask = false, int ztest = 2) {
    target(frame);
    constexpr uint64_t texture = 0x1000, mip = 0x1400, clut = 0x1800;
    for (int i = 0; i < 256; ++i)
        gs_px_write(palette, clut, 1, i & 15, i >> 4,
                    palette == PSMCT32
                        ? (0x20u + (i * 3 & 0x7f)) << 24 | uint32_t(i * 37 & 255) << 16 |
                              uint32_t(i * 19 & 255) << 8 | uint32_t(i * 7 & 255)
                        : uint32_t(i * 137 & 0xffff));
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            gs_px_write(PSMT8, texture, 2, x, y, (x * 7 + y * 13) & 255);
            gs_px_write(PSMT8, mip, 2, x >> 1, y >> 1, (x * 11 + y * 5 + 17) & 255);
        }
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            gs_px_write(frame, 0, 2, x, y, (x * 29 + y * 41) & 0xffff);
            gs_px_write(PSMZ16, 0x800, 2, x, y, 0x8000);
        }
    reg(R_TEX0_1, texture | 2ull << 14 | uint64_t(PSMT8) << 20 | 6ull << 26 | 6ull << 30 |
                      1ull << 34 | clut << 37 | uint64_t(palette) << 51 | 1ull << 61);
    reg(R_MIPTBP1_1, mip | 2ull << 14);
    reg(R_TEX1_1, mipmapped ? (1ull << 2 | 1ull << 5 | 5ull << 6) : (1ull << 5 | 1ull << 6));
    reg(R_ZBUF_1, 0x40 | 2ull << 24 | (zmask ? (1ull << 32) : 0ull));
    reg(R_ALPHA_1, alpha_mode);
    reg(R_DTHE, 1);
    reg(R_DIMX, 0x0123456701234567ull);
    auto stq_vtx = [](int x, int y, float s, float t, float q, uint32_t rgba, uint32_t z) {
        uint32_t sb, tb, qb;
        std::memcpy(&sb, &s, 4);
        std::memcpy(&tb, &t, 4);
        std::memcpy(&qb, &q, 4);
        reg(R_RGBAQ, uint64_t(rgba) | uint64_t(qb) << 32);
        reg(R_ST, uint64_t(sb) | uint64_t(tb) << 32);
        reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16 | uint64_t(z) << 32);
    };
    auto draw = [blend, stq_vtx](int test) {
        reg(R_TEST_1, test);
        reg(R_PRIM, blend ? 0x5c : 0x1c);
        stq_vtx(0, 0, 0.0f, 0.0f, 1.0f, 0xf3908742, 0x8000);
        stq_vtx(128, 0, 1.2f, 0.1f, 0.6f, 0xd0a06050, 0x7000);
        stq_vtx(0, 128, 0.1f, 1.3f, 0.5f, 0x407283ff, 0x9000);
        stq_vtx(128, 128, 1.4f, 1.5f, 0.35f, 0x6090a0c0, 0x9500);
    };
    const int base_test = (1 << 16) | (ztest << 17);
    std::vector<uint32_t> initial(gs_vram, gs_vram + (1u << 20));
    draw(base_test | 3); // ATE ALWAYS forces fallback path.
    std::vector<uint32_t> expected(gs_vram, gs_vram + initial.size());
    std::copy(initial.begin(), initial.end(), gs_vram);
    draw(base_test); // Fast modulated STQ path.
    CHECK(std::equal(expected.begin(), expected.end(), gs_vram));
}

static void modulated_stq_large(int tw, int th, uint64_t tbw, int alpha_mode) {
    target(PSMCT16);
    constexpr uint64_t texture = 0x1000, clut = 0x1800;
    const int w = 1 << tw, h = 1 << th;
    for (int i = 0; i < 256; ++i)
        gs_px_write(PSMCT32, clut, 1, i & 15, i >> 4,
                    (0x20u + (i * 3 & 0x7f)) << 24 | uint32_t(i * 37 & 255) << 16 |
                        uint32_t(i * 19 & 255) << 8 | uint32_t(i * 7 & 255));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            gs_px_write(PSMT8, texture, tbw, x, y,
                        (x * 7 + y * 13 + (x >> 6) * 19 + (y >> 6) * 29) & 255);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            gs_px_write(PSMCT16, 0, 2, x, y, (x * 29 + y * 41) & 0xffff);
            gs_px_write(PSMZ16, 0x800, 2, x, y, 0x8000);
        }
    reg(R_TEX0_1, texture | tbw << 14 | uint64_t(PSMT8) << 20 | uint64_t(tw) << 26 |
                      uint64_t(th) << 30 | 1ull << 34 | clut << 37 | uint64_t(PSMCT32) << 51 |
                      1ull << 61);
    reg(R_TEX1_1, (1ull << 5) | (1ull << 6));
    reg(R_ZBUF_1, 0x40 | 2ull << 24);
    reg(R_ALPHA_1, alpha_mode);
    auto stq_vtx = [](int x, int y, float s, float t, float q, uint32_t rgba, uint32_t z) {
        uint32_t sb, tb, qb;
        std::memcpy(&sb, &s, 4);
        std::memcpy(&tb, &t, 4);
        std::memcpy(&qb, &q, 4);
        reg(R_RGBAQ, uint64_t(rgba) | uint64_t(qb) << 32);
        reg(R_ST, uint64_t(sb) | uint64_t(tb) << 32);
        reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16 | uint64_t(z) << 32);
    };
    auto draw = [stq_vtx](int test) {
        reg(R_TEST_1, test);
        reg(R_PRIM, 0x5c);
        stq_vtx(0, 0, -0.25f, -0.15f, 1.0f, 0xf3908742, 0x8000);
        stq_vtx(128, 0, 1.75f, 0.35f, 0.6f, 0xd0a06050, 0x7000);
        stq_vtx(0, 128, 0.25f, 1.85f, 0.5f, 0x407283ff, 0x9000);
        stq_vtx(128, 128, 2.1f, 2.2f, 0.35f, 0x6090a0c0, 0x9500);
    };
    const int base_test = (1 << 16) | (2 << 17);
    std::vector<uint32_t> initial(gs_vram, gs_vram + (1u << 20));
    draw(base_test | 3);
    std::vector<uint32_t> expected(gs_vram, gs_vram + initial.size());
    std::copy(initial.begin(), initial.end(), gs_vram);
    draw(base_test);
    CHECK(std::equal(expected.begin(), expected.end(), gs_vram));
}

static void modulated_stq_alpha128(int prim) {
    target(PSMCT16);
    constexpr uint64_t texture = 0x1000, clut = 0x1800;
    for (int i = 0; i < 256; ++i)
        gs_px_write(PSMCT32, clut, 1, i & 15, i >> 4,
                    0x80000000u | uint32_t(i * 37 & 255) << 16 | uint32_t(i * 19 & 255) << 8 |
                        uint32_t(i * 7 & 255));
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
            gs_px_write(PSMT8, texture, 2, x, y, (x * 7 + y * 13) & 255);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            gs_px_write(PSMCT16, 0, 2, x, y, (x * 29 + y * 41) & 0xffff);
            gs_px_write(PSMZ16, 0x800, 2, x, y, 0x8000);
        }
    reg(R_TEX0_1, texture | 2ull << 14 | uint64_t(PSMT8) << 20 | 6ull << 26 | 6ull << 30 |
                      1ull << 34 | clut << 37 | uint64_t(PSMCT32) << 51 | 1ull << 61);
    reg(R_TEX1_1, (1ull << 5) | (1ull << 6));
    reg(R_ZBUF_1, 0x40 | 2ull << 24);
    reg(R_ALPHA_1, 0x88);
    reg(R_DTHE, 0);
    reg(R_COLCLAMP, 1);
    reg(R_FBA_1, 0);
    auto stq_vtx = [](int x, int y, float s, float t, float q, uint32_t rgba, uint32_t z) {
        uint32_t sb, tb, qb;
        std::memcpy(&sb, &s, 4);
        std::memcpy(&tb, &t, 4);
        std::memcpy(&qb, &q, 4);
        reg(R_RGBAQ, uint64_t(rgba) | uint64_t(qb) << 32);
        reg(R_ST, uint64_t(sb) | uint64_t(tb) << 32);
        reg(R_XYZ2, uint64_t(x * 16) | uint64_t(y * 16) << 16 | uint64_t(z) << 32);
    };
    auto draw = [prim, stq_vtx](int test) {
        reg(R_TEST_1, test);
        reg(R_PRIM, prim);
        stq_vtx(0, 0, -0.25f, -0.15f, 1.0f, 0x80908742, 0x8000);
        stq_vtx(128, 0, 1.75f, 0.35f, 0.6f, 0x80a06050, 0x7000);
        stq_vtx(0, 128, 0.25f, 1.85f, 0.5f, 0x807283ff, 0x9000);
        stq_vtx(128, 128, 2.1f, 2.2f, 0.35f, 0x8090a0c0, 0x9500);
    };
    const int base_test = (1 << 16) | (2 << 17);
    std::vector<uint32_t> initial(gs_vram, gs_vram + (1u << 20));
    draw(base_test | 3);
    std::vector<uint32_t> expected(gs_vram, gs_vram + initial.size());
    std::copy(initial.begin(), initial.end(), gs_vram);
    draw(base_test);
    CHECK(std::equal(expected.begin(), expected.end(), gs_vram));
}

static int test_main(int argc, char **argv) {
    CaseGroup cases(argc, argv);
    gs_init();
    cases.run("layouts", layouts);
    cases.run("transfer_and_sample", transfer_and_sample);
    cases.run("clut_16bit", clut_16bit);
    cases.run("dither", dither);
    cases.run("mipmaps", mipmaps);
    cases.run("pixel_pipeline", pixel_pipeline);
    cases.run("indexed_sprite_sample", indexed_sprite_sample);
    cases.run("indexed_sprite_blend_44", [] { indexed_sprite_blend(0x44); });
    cases.run("indexed_sprite_blend_48", [] { indexed_sprite_blend(0x48); });
    cases.run_heavy("sprite_equivalence", sprite_equivalence);
    cases.run("triangle_depth", triangle_depth);
    for (int frame : {PSMCT16, PSMCT32})
        for (bool blend : {false, true})
            for (int palette : {PSMCT32, PSMCT16}) {
                cases.run("modulated_strip", [&] { modulated_strip(palette, frame, blend); });
                for (bool mipmapped : {false, true}) {
                    cases.run("modulated_stq_strip",
                              [&] { modulated_stq_strip(palette, frame, blend, mipmapped); });
                    if (blend) {
                        cases.run("modulated_stq_blend", [&] {
                            modulated_stq_strip(palette, frame, true, mipmapped, 0x88, false, 2);
                        });
                        cases.run("modulated_stq_blend_flat", [&] {
                            modulated_stq_strip(palette, frame, true, mipmapped, 0x88, true, 1);
                        });
                    }
                }
            }
    cases.run("large_7_88", [] { modulated_stq_large(7, 7, 2, 0x88); });
    cases.run("large_7_44", [] { modulated_stq_large(7, 7, 2, 0x44); });
    cases.run("large_8_88", [] { modulated_stq_large(8, 8, 4, 0x88); });
    cases.run("large_8_44", [] { modulated_stq_large(8, 8, 4, 0x44); });
    cases.run("alpha128_triangle_strip", [] { modulated_stq_alpha128(0x54); });
    cases.run("alpha128_strip", [] { modulated_stq_alpha128(0x5c); });
    cases.run("fractional_triangle", fractional_triangle);
    cases.run("raster_workload", raster_workload);
    // Frame sizes the GS can address: the scissor holds 11 bits and the frame width 6 bits of
    // pages.
    constexpr std::pair<int, int> kSizes[] = {
        {1337, 777}, {419, 1999}, {984, 37}, {37, 984}, {2000, 3}};
    for (const auto &size : kSizes)
        cases.run("sized_frame", [&] { sized_frame(size.first, size.second); });
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
