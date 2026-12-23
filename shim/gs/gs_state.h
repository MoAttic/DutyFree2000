// SPDX-License-Identifier: GPL-3.0-or-later
// The GS register file and local memory, shared by the transfer code (gs.cpp) and the drawing
// backend (gs_draw.cpp). Local memory holds the textures, the CLUTs and the transfers. The frame
// and depth buffers live on the GPU, owned by the renderer bridge.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

enum GsReg {
    R_PRIM = 0x00,
    R_RGBAQ = 0x01,
    R_ST = 0x02,
    R_UV = 0x03,
    R_XYZF2 = 0x04,
    R_XYZ2 = 0x05,
    R_TEX0_1 = 0x06,
    R_TEX0_2 = 0x07,
    R_CLAMP_1 = 0x08,
    R_CLAMP_2 = 0x09,
    R_FOG = 0x0a,
    R_XYZF3 = 0x0c,
    R_XYZ3 = 0x0d,
    R_TEX1_1 = 0x14,
    R_TEX1_2 = 0x15,
    R_TEX2_1 = 0x16,
    R_TEX2_2 = 0x17,
    R_XYOFFSET_1 = 0x18,
    R_XYOFFSET_2 = 0x19,
    R_PRMODECONT = 0x1a,
    R_PRMODE = 0x1b,
    R_TEXCLUT = 0x1c,
    R_SCANMSK = 0x22,
    R_MIPTBP1_1 = 0x34,
    R_MIPTBP1_2 = 0x35,
    R_MIPTBP2_1 = 0x36,
    R_MIPTBP2_2 = 0x37,
    R_TEXA = 0x3b,
    R_FOGCOL = 0x3d,
    R_TEXFLUSH = 0x3f,
    R_SCISSOR_1 = 0x40,
    R_SCISSOR_2 = 0x41,
    R_ALPHA_1 = 0x42,
    R_ALPHA_2 = 0x43,
    R_DIMX = 0x44,
    R_DTHE = 0x45,
    R_COLCLAMP = 0x46,
    R_TEST_1 = 0x47,
    R_TEST_2 = 0x48,
    R_PABE = 0x49,
    R_FBA_1 = 0x4a,
    R_FBA_2 = 0x4b,
    R_FRAME_1 = 0x4c,
    R_FRAME_2 = 0x4d,
    R_ZBUF_1 = 0x4e,
    R_ZBUF_2 = 0x4f,
    R_BITBLTBUF = 0x50,
    R_TRXPOS = 0x51,
    R_TRXREG = 0x52,
    R_TRXDIR = 0x53,
    R_HWREG = 0x54,
    R_SIGNAL = 0x60,
    R_FINISH = 0x61,
    R_LABEL = 0x62
};
enum Psm {
    PSMCT32 = 0x00,
    PSMCT24 = 0x01,
    PSMCT16 = 0x02,
    PSMCT16S = 0x0a,
    PSMT8 = 0x13,
    PSMT4 = 0x14,
    PSMT8H = 0x1b,
    PSMT4HL = 0x24,
    PSMT4HH = 0x2c,
    PSMZ32 = 0x30,
    PSMZ24 = 0x31,
    PSMZ16 = 0x32,
    PSMZ16S = 0x3a
};

extern uint64_t gs_reg[0x80]; // by register number
extern uint32_t *gs_vram;     // 1M words, 4 MB
extern uint64_t gs_vram_gen;
// Write stamps per 8 KB page, the write generation of the lifted texel cache. Each write to a page
// takes the next value of gs_write_clock, so a texture is stale when the largest stamp over its
// pages is not the one it was lifted at. gs_px_write stamps its page, and the transfer and draw
// code stamp the pages a rectangle can touch.
inline constexpr uint32_t kGsPages = 512;
extern uint64_t gs_page_stamp[kGsPages];
extern uint64_t gs_write_clock;
struct GsPageSpan {
    uint32_t first = 0, count = 0; // pages first, first + 1 and on, modulo kGsPages
};
GsPageSpan gs_rect_pages(int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h);
void gs_vram_stamp(const GsPageSpan &span);
void gs_vram_mark_rect(int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h);
void gs_vram_mark_all();
uint64_t gs_span_stamp(const GsPageSpan &span);
inline void gs_stamp_word(uint32_t word) {
    ++gs_vram_gen;
    gs_page_stamp[(word >> 11) & (kGsPages - 1)] = ++gs_write_clock;
}
// The register file, local memory, texel lift cache and these display registers belong to the
// raster thread. The guest thread reads them only after dfs::gs::drain. The CSR is atomic because
// the guest polls it while the raster thread sets its bits.
extern std::atomic<uint64_t> gs_csr;
extern uint64_t gs_imr, gs_pmode, gs_smode1, gs_smode2, gs_dispfb[2], gs_display[2], gs_bgcolor,
    gs_extbuf;

// The GS addresses its local memory with 11 bit coordinates, so no buffer, scissor or display read
// can pass 2048. This is the hardware's address space, not a limit on what the host may show.
inline constexpr int kGsCoordSpan = 2048;
inline constexpr uint8_t kGsBt32[4][8] = {
    {0, 1, 4, 5, 16, 17, 20, 21},
    {2, 3, 6, 7, 18, 19, 22, 23},
    {8, 9, 12, 13, 24, 25, 28, 29},
    {10, 11, 14, 15, 26, 27, 30, 31},
};
inline constexpr uint8_t kGsBt16[8][4] = {
    {0, 2, 8, 10},    {1, 3, 9, 11},    {4, 6, 12, 14},   {5, 7, 13, 15},
    {16, 18, 24, 26}, {17, 19, 25, 27}, {20, 22, 28, 30}, {21, 23, 29, 31},
};
inline constexpr uint8_t kGsBt16s[8][4] = {
    {0, 2, 16, 18}, {1, 3, 17, 19}, {8, 10, 24, 26},  {9, 11, 25, 27},
    {4, 6, 20, 22}, {5, 7, 21, 23}, {12, 14, 28, 30}, {13, 15, 29, 31},
};

inline constexpr int gs_w32(int x, int y) {
    return (x & 1) + ((y & 1) << 1) + ((x >> 1) << 2);
}

struct GsColumnLane {
    uint8_t word, shift;
};

template <int Width, int Bits> constexpr auto gs_indexed_columns() {
    std::array<std::array<GsColumnLane, Width>, 16> table{};
    for (int y = 0; y < 16; ++y) {
        const int column = y >> 2;
        const int swap = ((y >> 1) ^ column) & 1;
        for (int x = 0; x < Width; ++x) {
            const int word = column * 16 + gs_w32((x & 7) ^ (swap * 4), y & 1);
            const int shift = (((x >> 3) * 2) + ((y >> 1) & 1)) * Bits;
            table[y][x] = {static_cast<uint8_t>(word), static_cast<uint8_t>(shift)};
        }
    }
    return table;
}

inline constexpr auto kGsColumns8 = gs_indexed_columns<16, 8>();
inline constexpr auto kGsColumns4 = gs_indexed_columns<32, 4>();

inline uint32_t gs_psm_bits(int psm) {
    switch (psm) {
    case PSMCT32:
    case PSMZ32:
    case PSMCT24:
    case PSMZ24:
        return 32;
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S:
        return 16;
    case PSMT8:
    case PSMT8H:
        return 8;
    case PSMT4:
    case PSMT4HL:
    case PSMT4HH:
        return 4;
    }
    return 32;
}

struct GsPixelLocation {
    uint32_t word, mask;
    int shift;
};

inline uint32_t gs_word32(uint32_t bp, uint32_t bw, int x, int y) {
    const uint32_t page = (y >> 5) * bw + (x >> 6);
    const uint32_t blk = (kGsBt32[(y & 31) >> 3][(x & 63) >> 3] + bp + (page << 5));
    const uint32_t inblk = (((y & 7) >> 1) << 4) + gs_w32(x & 7, y & 1);
    return ((blk << 6) + inblk) & 0xFFFFFu;
}

inline constexpr GsPixelLocation gs_locate(int psm, uint32_t bp, uint32_t bw, int x, int y) {
    const bool z = (psm & 0x30) == 0x30;
    uint32_t page, blk, inblk, mask = 0xFFFFFFFFu;
    int shift = 0;
    switch (psm) {
    case PSMCT32:
    case PSMCT24:
    case PSMZ32:
    case PSMZ24:
    case PSMT8H:
    case PSMT4HL:
    case PSMT4HH: {
        page = (y >> 5) * bw + (x >> 6);
        blk = kGsBt32[(y & 31) >> 3][(x & 63) >> 3];
        inblk = (((y & 7) >> 1) << 4) + gs_w32(x & 7, y & 1);
        switch (psm) {
        case PSMCT24:
        case PSMZ24:
            mask = 0xFFFFFFu;
            break;
        case PSMT8H:
            mask = 255u;
            shift = 24;
            break;
        case PSMT4HL:
            mask = 15u;
            shift = 24;
            break;
        case PSMT4HH:
            mask = 15u;
            shift = 28;
            break;
        }
        break;
    }
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S: {
        page = (y >> 6) * bw + (x >> 6);
        const auto &blocks = (psm & 8) ? kGsBt16s : kGsBt16;
        blk = blocks[(y & 63) >> 3][(x & 63) >> 4];
        inblk = (((y & 7) >> 1) << 4) + gs_w32(x & 7, y & 1);
        mask = 0xFFFFu;
        shift = (x & 8) * 2;
        break;
    }
    case PSMT8: {
        page = (y >> 6) * (bw >> 1) + (x >> 7);
        blk = kGsBt32[(y & 63) >> 4][(x & 127) >> 4];
        const GsColumnLane lane = kGsColumns8[y & 15][x & 15];
        inblk = lane.word;
        mask = 255u;
        shift = lane.shift;
        break;
    }
    default: { // PSMT4
        page = (y >> 7) * (bw >> 1) + (x >> 7);
        blk = kGsBt16[(y & 127) >> 4][(x & 127) >> 5];
        const GsColumnLane lane = kGsColumns4[y & 15][x & 31];
        inblk = lane.word;
        mask = 15u;
        shift = lane.shift;
        break;
    }
    }
    blk += bp + (page << 5);
    if (z)
        blk ^= 24u;
    return {((blk << 6) + inblk) & 0xFFFFFu, mask, shift};
}

inline uint32_t gs_px_read(int psm, uint32_t bp, uint32_t bw, int x, int y) {
    if (psm == PSMCT32)
        return gs_vram[gs_word32(bp, bw, x, y)];
    if (psm == PSMZ32) {
        const uint32_t page = (y >> 5) * bw + (x >> 6);
        const uint32_t blk = (kGsBt32[(y & 31) >> 3][(x & 63) >> 3] + bp + (page << 5)) ^ 24u;
        const uint32_t inblk = (((y & 7) >> 1) << 4) + gs_w32(x & 7, y & 1);
        return gs_vram[((blk << 6) + inblk) & 0xFFFFFu];
    }
    const GsPixelLocation loc = gs_locate(psm, bp, bw, x, y);
    return (gs_vram[loc.word] >> loc.shift) & loc.mask;
}

/** The buffer a pixel store addresses: its pixel format, base block pointer and width in pages. */
struct GsBuffer {
    int psm;
    uint32_t bp;
    uint32_t bw;
};
/** Stores a pixel without stamping its page and returns the word it landed in. A caller that
 *  writes many pixels stamps the pages of the whole rectangle once instead. */
inline uint32_t gs_px_store(const GsBuffer &buffer, int x, int y, uint32_t val) {
    const int psm = buffer.psm;
    const uint32_t bp = buffer.bp;
    const uint32_t bw = buffer.bw;
    if (psm == PSMCT32) {
        const uint32_t word = gs_word32(bp, bw, x, y);
        gs_vram[word] = val;
        return word;
    }
    if (psm == PSMZ32) {
        const uint32_t page = (y >> 5) * bw + (x >> 6);
        const uint32_t blk = (kGsBt32[(y & 31) >> 3][(x & 63) >> 3] + bp + (page << 5)) ^ 24u;
        const uint32_t inblk = (((y & 7) >> 1) << 4) + gs_w32(x & 7, y & 1);
        const uint32_t zword = ((blk << 6) + inblk) & 0xFFFFFu;
        gs_vram[zword] = val;
        return zword;
    }
    const GsPixelLocation loc = gs_locate(psm, bp, bw, x, y);
    uint32_t &word = gs_vram[loc.word];
    word = (word & ~(loc.mask << loc.shift)) | ((val & loc.mask) << loc.shift);
    return loc.word;
}

/** Stores a pixel and stamps the page it landed in, so the texel lift sees the write. */
inline void gs_px_write(int psm, uint32_t bp, uint32_t bw, int x, int y, uint32_t val) {
    gs_stamp_word(gs_px_store({psm, bp, bw}, x, y, val));
}

// The packet id seam. The GS has no register at this number, so a GIF A+D write of a native draw id
// to it places that draw in the packet stream. It draws in order with the guest draws into the same
// frame buffer, and a replay of the packets draws it again. An id that was released draws nothing.
inline constexpr int R_NATIVE_DRAW = 0x7e;
// Fills the four words of a one quadword A+D packet, a GIF tag then the register write: eop, one
// loop, one A+D register.
inline void gs_native_packet(uint64_t id, uint64_t (&packet)[4]) {
    packet[0] = 1ull << 60 | 0x8001;
    packet[1] = 0xE;
    packet[2] = id;
    packet[3] = R_NATIVE_DRAW;
}
void draw_native_id(uint64_t id);

// The texel lift: a guest texture and its CLUT decoded once from GS memory into a linear native
// record, registered by content, and found again by descriptor while its pages are not written.
// Pages a live GPU target owns never lift, the bridge samples a copy of the target instead.
extern uint64_t gs_lift_lifts, gs_lift_hits;
size_t gs_lift_entries();
// The handle of the TEX0 of a context at a mip level, or the registry's no texture handle when it
// cannot lift. gs_guest_texel is the texel the guest decoder gives at x and y, as 0xAABBGGRR.
uint32_t gs_lift_handle(int ctx, int level);
uint32_t gs_guest_texel(int ctx, int level, int x, int y);
// The native draws the packet id seam handed to the renderer bridge.
extern uint64_t gs_native_draws;

namespace dfs::renderer {
struct GsDisplay;
}
// The display registers decoded into the buffer the guest shows, or false when no display circuit
// is on or the size is not one the GS can address. Raster thread only.
bool gs_display_decode(dfs::renderer::GsDisplay &out);
// Pulls the pixels of a rectangle that a live GPU target owns into local memory, before the guest
// or the CLUT load reads them. A rectangle no target owns is left alone. Raster thread only.
void gs_target_read(int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h);
// Pushes the pixels of a rectangle of local memory into the live GPU target that owns it, after the
// guest wrote them. A rectangle no target owns is left alone. Raster thread only.
void gs_target_write(int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h);

// the drawing backend: called by the register writes of gs.cpp
void draw_vertex_kick(int reg, bool kick); // XYZ2, XYZF2 kick, XYZ3 and XYZF3 do not
void draw_prim_changed();
void draw_tex0_written(int ctx, uint64_t tex0);
void draw_report(FILE *f);
extern uint64_t gs_prims_drawn, gs_prim_kinds[8], gs_vertices;
