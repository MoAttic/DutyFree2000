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

/** The GS register numbers a GIF address and data write names. */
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
/** The pixel storage formats a buffer or a texture can use. */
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

// The sizes of the register file and of local memory, and the units its addresses count in.
inline constexpr int kGsRegCount = 0x80;
inline constexpr uint32_t kGsVramWords = 1u << 20;
inline constexpr uint32_t kGsVramWordMask = kGsVramWords - 1;
inline constexpr int kGsPrimKinds = 8;
inline constexpr int kGsPageWordShift = 11;
inline constexpr int kGsPageBlockShift = 5;
inline constexpr uint32_t kGsPageBlocks = 1u << kGsPageBlockShift;
inline constexpr int kGsBlockWordShift = 6;

extern uint64_t gs_reg[kGsRegCount]; // by register number
extern uint32_t *gs_vram;            // 1M words, 4 MB
// A load replaced a range of bytes of local memory, so what was lifted from it is out of date.
void gs_vram_replaced(size_t from, size_t count);
extern uint64_t gs_vram_gen;
// Write stamps per 8 KB page, the write generation of the lifted texel cache. Each write to a page
// takes the next value of gs_write_clock, so a texture is stale when the largest stamp over its
// pages is not the one it was lifted at. gs_px_write stamps its page, and the transfer and draw
// code stamp the pages a rectangle can touch.
inline constexpr uint32_t kGsPages = 512;
extern uint64_t gs_page_stamp[kGsPages];
extern uint64_t gs_write_clock;
/** A run of local memory pages, counted from the first page and wrapping at kGsPages. */
struct GsPageSpan {
    uint32_t first = 0, count = 0; // pages first, first + 1 and on, modulo kGsPages
};
/** The buffer a pixel store addresses: its pixel format, base block pointer and width in pages. */
struct GsBuffer {
    int psm;
    uint32_t bp;
    uint32_t bw;
};
/** A rectangle of pixels by its corner and size. */
struct GsRect {
    int x, y, w, h;
};
GsPageSpan gs_rect_pages(const GsBuffer &buffer, const GsRect &rect);
void gs_vram_stamp(const GsPageSpan &span);
void gs_vram_mark_rect(const GsBuffer &buffer, const GsRect &rect);
void gs_vram_mark_all();
uint64_t gs_span_stamp(const GsPageSpan &span);
/** Stamps the page that holds a word of local memory with the next write clock value. */
inline void gs_stamp_word(uint32_t word) {
    ++gs_vram_gen;
    gs_page_stamp[(word >> kGsPageWordShift) & (kGsPages - 1)] = ++gs_write_clock;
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

// How a pixel sits in its block and word, named by what each number selects.
inline constexpr uint32_t kGsBits32 = 32;
inline constexpr uint32_t kGsBits16 = 16;
inline constexpr uint32_t kGsBits8 = 8;
inline constexpr uint32_t kGsBits4 = 4;
inline constexpr uint32_t kGsZBlockXor = 24;
inline constexpr int kGsZFormatBits = 0x30;
inline constexpr int kGsSwizzledBit = 8;
inline constexpr int kGsBlockRowMask = 7;
inline constexpr int kGsRowPairShift = 4;
inline constexpr int kGsColumnPairMask = 6;
inline constexpr int kGsHalfwordPixelBit = 8;
inline constexpr uint32_t kGsMask24 = 0xFFFFFFu;
inline constexpr uint32_t kGsMask16 = 0xFFFFu;
inline constexpr uint32_t kGsMask8 = 255u;
inline constexpr uint32_t kGsMask4 = 15u;
inline constexpr uint32_t kGsMaskWord = 0xFFFFFFFFu;
inline constexpr int kGsHighByteShift = 24;
inline constexpr int kGsHighNibbleShift = 28;
inline constexpr int kGsColumnRowMask = 15;
inline constexpr int kGsColumn8Mask = 15;
inline constexpr int kGsColumn4Mask = 31;

/** The word of a 32 bit block that holds the pixel at column x and row y of the block. */
inline constexpr int gs_w32(int x, int y) {
    return (x & 1) + ((y & 1) << 1) + ((x >> 1) << 2);
}

/** The word and bit shift of one pixel inside a column of a block of an indexed format. */
struct GsColumnLane {
    uint8_t word, shift;
};

/** Builds the lookup of the words and shifts that an indexed format places its pixels at. */
template <int Width, int Bits> constexpr auto gs_indexed_columns() {
    constexpr int kRows = 16;
    constexpr int kColumnWords = 16;
    constexpr int kLaneMask = 7;
    constexpr int kSwapLanes = 4;
    constexpr int kGroupShift = 3;
    std::array<std::array<GsColumnLane, static_cast<size_t>(Width)>, static_cast<size_t>(kRows)>
        table{};
    for (int y = 0; y < kRows; ++y) {
        const int column = y >> 2;
        const int swap = ((y >> 1) ^ column) & 1;
        for (int x = 0; x < Width; ++x) {
            const int word =
                column * kColumnWords + gs_w32((x & kLaneMask) ^ (swap * kSwapLanes), y & 1);
            const int shift = (((x >> kGroupShift) * 2) + ((y >> 1) & 1)) * Bits;
            table[static_cast<size_t>(y)][static_cast<size_t>(x)] = {static_cast<uint8_t>(word),
                                                                     static_cast<uint8_t>(shift)};
        }
    }
    return table;
}

inline constexpr auto kGsColumns8 = gs_indexed_columns<16, 8>();
inline constexpr auto kGsColumns4 = gs_indexed_columns<32, 4>();

/** Returns the bits one pixel of a format takes, which is 32 for a format it does not know. */
inline uint32_t gs_psm_bits(int psm) {
    switch (psm) {
    case PSMCT32:
    case PSMZ32:
    case PSMCT24:
    case PSMZ24:
        return kGsBits32;
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S:
        return kGsBits16;
    case PSMT8:
    case PSMT8H:
        return kGsBits8;
    case PSMT4:
    case PSMT4HL:
    case PSMT4HH:
        return kGsBits4;
    default:
        break;
    }
    return kGsBits32;
}

/** The four page layouts of local memory: whole words, half words, byte indexed and nibble indexed.
 */
enum class GsLayout { Word32, Half16, Index8, Index4 };

/** Returns the page layout a pixel format uses, and the nibble indexed layout for any other. */
inline constexpr GsLayout gs_layout_of(int psm) {
    switch (psm) {
    case PSMCT32:
    case PSMCT24:
    case PSMZ32:
    case PSMZ24:
    case PSMT8H:
    case PSMT4HL:
    case PSMT4HH:
        return GsLayout::Word32;
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S:
        return GsLayout::Half16;
    case PSMT8:
        return GsLayout::Index8;
    default:
        return GsLayout::Index4;
    }
}

/** The shape of one page as bit shifts, which are the page and block size in pixels as powers of
 *  two and the shift that turns a buffer width into the pages across. */
struct GsPageShape {
    int page_x, page_y;
    int block_x, block_y;
    int width_shift;
};
inline constexpr GsPageShape kGsShape32 = {6, 5, 3, 3, 0};
inline constexpr GsPageShape kGsShape16 = {6, 6, 4, 3, 0};
inline constexpr GsPageShape kGsShape8 = {7, 6, 4, 4, 1};
inline constexpr GsPageShape kGsShape4 = {7, 7, 5, 4, 1};

/** Returns the page shape of a layout. */
inline constexpr const GsPageShape &gs_shape(GsLayout layout) {
    switch (layout) {
    case GsLayout::Word32:
        return kGsShape32;
    case GsLayout::Half16:
        return kGsShape16;
    case GsLayout::Index8:
        return kGsShape8;
    case GsLayout::Index4:
    default:
        return kGsShape4;
    }
}

/** Returns the pages that lie above the scanline y, counted in pages across the buffer. */
inline constexpr uint32_t gs_row_page(const GsPageShape &shape, uint32_t bw, int y) {
    return static_cast<uint32_t>(y >> shape.page_y) * (bw >> shape.width_shift);
}

/** Returns the row of a block order table that holds the scanline y. */
template <size_t Rows, size_t Cols>
inline constexpr const uint8_t *gs_block_row(const uint8_t (&order)[Rows][Cols],
                                             const GsPageShape &shape, int y) {
    return order[(y & ((1 << shape.page_y) - 1)) >> shape.block_y];
}

/** Returns the block order row of a layout for the scanline y. */
inline constexpr const uint8_t *gs_order_row(GsLayout layout, int psm, int y) {
    switch (layout) {
    case GsLayout::Word32:
        return gs_block_row(kGsBt32, kGsShape32, y);
    case GsLayout::Half16:
        return gs_block_row((psm & kGsSwizzledBit) ? kGsBt16s : kGsBt16, kGsShape16, y);
    case GsLayout::Index8:
        return gs_block_row(kGsBt32, kGsShape8, y);
    case GsLayout::Index4:
    default:
        return gs_block_row(kGsBt16, kGsShape4, y);
    }
}

/** Returns the block of column x on a scanline whose page row and block order row are known. */
inline constexpr uint32_t gs_row_block(const GsPageShape &shape, const uint8_t *block_row,
                                       uint32_t row_page, uint32_t bp, int x) {
    return block_row[(x & ((1 << shape.page_x) - 1)) >> shape.block_x] + bp +
           ((row_page + static_cast<uint32_t>(x >> shape.page_x)) << kGsPageBlockShift);
}

/** Returns the word of local memory at a word of a block, wrapped to the 4 MB of the memory. */
inline constexpr uint32_t gs_word_of(uint32_t blk, uint32_t inblk) {
    return ((blk << kGsBlockWordShift) + inblk) & kGsVramWordMask;
}

/** Returns the part of a word of a 32 bit block that depends on the scanline y. */
inline constexpr uint32_t gs_inblk_row(int y) {
    return static_cast<uint32_t>(((y & kGsBlockRowMask) >> 1) << kGsRowPairShift) +
           static_cast<uint32_t>((y & 1) << 1);
}

/** Returns the part of a word of a 32 bit block that depends on the column x. */
inline constexpr uint32_t gs_inblk_col(int x) {
    return static_cast<uint32_t>((x & 1) + ((x & kGsColumnPairMask) << 1));
}

/** Returns the word of a 32 bit block that holds the pixel at x and y. */
inline constexpr uint32_t gs_inblk32(int x, int y) {
    return gs_inblk_row(y) + gs_inblk_col(x);
}

/** Tells whether a pixel format is one of the depth formats, which swizzle their blocks. */
inline constexpr bool gs_is_z(int psm) {
    return (psm & kGsZFormatBits) == kGsZFormatBits;
}

/** Returns the bit shift of the half word that holds the pixel at column x of a 16 bit format. */
inline constexpr int gs_half_shift(int x) {
    return (x & kGsHalfwordPixelBit) * 2;
}

/** Where a pixel sits inside its block: the word of the block, the mask of its bits and the shift.
 */
struct GsLane {
    uint32_t word, mask;
    int shift;
};

/** Returns the lane of a pixel of a whole word layout, which narrows for the high byte formats. */
inline constexpr GsLane gs_lane_word32(int psm, int x, int y) {
    const uint32_t word = gs_inblk32(x, y);
    switch (psm) {
    case PSMCT24:
    case PSMZ24:
        return {word, kGsMask24, 0};
    case PSMT8H:
        return {word, kGsMask8, kGsHighByteShift};
    case PSMT4HL:
        return {word, kGsMask4, kGsHighByteShift};
    case PSMT4HH:
        return {word, kGsMask4, kGsHighNibbleShift};
    default:
        return {word, kGsMaskWord, 0};
    }
}

/** Returns the lane of the pixel at x and y for a layout. */
inline constexpr GsLane gs_lane(GsLayout layout, int psm, int x, int y) {
    switch (layout) {
    case GsLayout::Word32:
        return gs_lane_word32(psm, x, y);
    case GsLayout::Half16:
        return {gs_inblk32(x, y), kGsMask16, gs_half_shift(x)};
    case GsLayout::Index8: {
        const GsColumnLane lane = kGsColumns8[y & kGsColumnRowMask][x & kGsColumn8Mask];
        return {lane.word, kGsMask8, lane.shift};
    }
    case GsLayout::Index4:
    default: {
        const GsColumnLane lane = kGsColumns4[y & kGsColumnRowMask][x & kGsColumn4Mask];
        return {lane.word, kGsMask4, lane.shift};
    }
    }
}

/** Returns the block of a 32 bit pixel counted from the base block pointer. */
inline constexpr uint32_t gs_block32(uint32_t bp, uint32_t bw, int x, int y) {
    return gs_row_block(kGsShape32, gs_block_row(kGsBt32, kGsShape32, y),
                        gs_row_page(kGsShape32, bw, y), bp, x);
}

/** Returns the word of local memory that holds a 32 bit color pixel. */
inline uint32_t gs_word32(uint32_t bp, uint32_t bw, int x, int y) {
    return gs_word_of(gs_block32(bp, bw, x, y), gs_inblk32(x, y));
}

/** Returns the word of local memory that holds a 32 bit depth pixel, whose blocks swizzle. */
inline uint32_t gs_word32z(uint32_t bp, uint32_t bw, int x, int y) {
    return gs_word_of(gs_block32(bp, bw, x, y) ^ kGsZBlockXor, gs_inblk32(x, y));
}

/** Where a pixel lives in local memory: its word, the mask of its bits and their shift. */
struct GsPixelLocation {
    uint32_t word, mask;
    int shift;
};

/** Locates the pixel at x and y of a buffer in local memory for any pixel format. */
inline constexpr GsPixelLocation gs_locate(int psm, uint32_t bp, uint32_t bw, int x, int y) {
    const GsLayout layout = gs_layout_of(psm);
    const GsPageShape &shape = gs_shape(layout);
    const uint32_t blk =
        gs_row_block(shape, gs_order_row(layout, psm, y), gs_row_page(shape, bw, y), bp, x);
    const GsLane lane = gs_lane(layout, psm, x, y);
    return {gs_word_of(gs_is_z(psm) ? blk ^ kGsZBlockXor : blk, lane.word), lane.mask, lane.shift};
}

/** Reads the pixel at x and y of a buffer from local memory. */
inline uint32_t gs_px_read(int psm, uint32_t bp, uint32_t bw, int x, int y) {
    if (psm == PSMCT32) {
        return gs_vram[gs_word32(bp, bw, x, y)];
    }
    if (psm == PSMZ32) {
        return gs_vram[gs_word32z(bp, bw, x, y)];
    }
    const GsPixelLocation loc = gs_locate(psm, bp, bw, x, y);
    return (gs_vram[loc.word] >> loc.shift) & loc.mask;
}

/** Stores a pixel without stamping its page and returns the word it landed in. A caller that
 *  writes many pixels stamps the pages of the whole rectangle once instead. */
inline uint32_t gs_px_store(const GsBuffer &buffer, int x, int y, uint32_t val) {
    if (buffer.psm == PSMCT32) {
        const uint32_t word = gs_word32(buffer.bp, buffer.bw, x, y);
        gs_vram[word] = val;
        return word;
    }
    if (buffer.psm == PSMZ32) {
        const uint32_t zword = gs_word32z(buffer.bp, buffer.bw, x, y);
        gs_vram[zword] = val;
        return zword;
    }
    const GsPixelLocation loc = gs_locate(buffer.psm, buffer.bp, buffer.bw, x, y);
    uint32_t &word = gs_vram[loc.word];
    word = (word & ~(loc.mask << loc.shift)) | ((val & loc.mask) << loc.shift);
    return loc.word;
}

/** Stores a pixel and stamps the page it landed in, so the texel lift sees the write. */
inline void gs_px_write(const GsBuffer &buffer, int x, int y, uint32_t val) {
    gs_stamp_word(gs_px_store(buffer, x, y, val));
}

// The packet id seam. The GS has no register at this number, so a GIF A+D write of a native draw id
// to it places that draw in the packet stream. It draws in order with the guest draws into the same
// frame buffer, and a replay of the packets draws it again. An id that was released draws nothing.
inline constexpr int R_NATIVE_DRAW = 0x7e;
// The four words of a one quadword A+D packet: the GIF tag, the A+D register, the data and its
// address.
inline constexpr int kGsPacketWords = 4;
inline constexpr int kGsPacketTag = 0;
inline constexpr int kGsPacketRegisters = 1;
inline constexpr int kGsPacketData = 2;
inline constexpr int kGsPacketAddress = 3;
// A GIF tag of one loop and one register that ends the packet, and the A+D register descriptor.
inline constexpr uint64_t kGsPacketEndTag = (1ull << 60) | 0x8001;
inline constexpr uint64_t kGsPacketAdDescriptor = 0xE;
/** Fills the four words of a one quadword A+D packet, a GIF tag then the register write: eop, one
 *  loop, one A+D register. */
inline void gs_native_packet(uint64_t id, uint64_t (&packet)[kGsPacketWords]) {
    packet[kGsPacketTag] = kGsPacketEndTag;
    packet[kGsPacketRegisters] = kGsPacketAdDescriptor;
    packet[kGsPacketData] = id;
    packet[kGsPacketAddress] = R_NATIVE_DRAW;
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
void gs_target_read(const GsBuffer &buffer, int x, int y, int w, int h);
// Pushes the pixels of a rectangle of local memory into the live GPU target that owns it, after the
// guest wrote them. A rectangle no target owns is left alone. Raster thread only.
void gs_target_write(const GsBuffer &buffer, int x, int y, int w, int h);

// the drawing backend: called by the register writes of gs.cpp
void draw_vertex_kick(int reg, bool kick); // XYZ2, XYZF2 kick, XYZ3 and XYZF3 do not
void draw_prim_changed();
void draw_tex0_written(int ctx, uint64_t tex0);
void draw_report(FILE *f);
extern uint64_t gs_prims_drawn, gs_prim_kinds[kGsPrimKinds], gs_vertices;
