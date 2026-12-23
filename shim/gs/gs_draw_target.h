// SPDX-License-Identifier: GPL-3.0-or-later
// The decoded target of a draw and the frame and depth addressing, internal to shim/gs.
#pragma once
#include "gs/gs_draw_tex.h"
#include <array>
#include <bit>

namespace dfs::gs_draw {
/** Everything a draw needs from the registers, decoded once: frame and depth buffer layout,
 * scissor, tests, blend equation, dither and the texture. */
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

/** Applies one alpha test comparison of TEST to a pixel alpha and the reference. */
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

/** The address tables of one row of the frame or depth buffer, so a span turns an X into a word or
 * halfword index with an add and a lookup. Frame and depth bases are page aligned. Within a page
 * the row and column select disjoint bits, and depth toggles block bits 3 and 4 independently
 * across the row and column tables. */
struct PixelRow {
    /** Builds the word offsets of 64 columns for a format, with an optional bit flip for depth. */
    static constexpr auto columns(int format, uint32_t xor_mask = 0) {
        std::array<uint16_t, 64> words{};
        for (int x = 0; x < 64; ++x)
            words[x] = static_cast<uint16_t>(gs_locate(format, 0, 0, x, 0).word ^ xor_mask);
        return words;
    }
    /** Builds the halfword offsets of 64 columns from their word offsets. */
    static constexpr auto half_columns(const std::array<uint16_t, 64> &words) {
        std::array<uint16_t, 64> halves{};
        for (int x = 0; x < 64; ++x)
            halves[x] = static_cast<uint16_t>((words[x] << 1) | ((x >> 3) & 1));
        return halves;
    }
    /** Builds the word offsets of the 32 rows of a 32 bit page. */
    static constexpr auto rows32(int format, uint32_t xor_mask = 0) {
        std::array<uint16_t, 32> words{};
        for (int y = 0; y < 32; ++y)
            words[y] = static_cast<uint16_t>(gs_locate(format, 0, 1, 0, y).word ^ xor_mask);
        return words;
    }
    /** Builds the word offsets of the 64 rows of a 16 bit page. */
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

    /** Makes an empty row that has no tables. */
    PixelRow() = default;

    /** Makes the row for a format, page base, width in pages and line. It stays empty for an
     * unaligned base or a format with no table. */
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

    /** Gives the word index of the pixel at an X. */
    uint32_t word_at(int x) const {
        return (base + ((x >> 6) << 11) + offsets[x & 63]) & 0xfffff;
    }

    /** Gives the halfword index of the pixel at an X in a 16 bit row. */
    uint32_t half_at(int x) const {
        return (half_base + ((x >> 6) << 12) + half_offsets[x & 63]) & 0x1fffff;
    }

    /** Locates the pixel at an X, through the tables when the row has them and through the general
     * locator otherwise. */
    GsPixelLocation at(int x) const {
        if (!offsets)
            return gs_locate(format, bp, bw, x, y);
        return {word_at(x), mask, mask == 0xffff ? (x & 8) * 2 : 0};
    }

    /** Locates a 16 bit pixel of a color row at an X. */
    GsPixelLocation at16(int x) const {
        return {word_at(x), 0xffff, (x & 8) * 2};
    }

    /** Locates a 16 bit depth value at an X. */
    GsPixelLocation at_z16(int x) const {
        return {word_at(x), 0xffff, (x & 8) * 2};
    }
};

/** The frame and depth rows of one scanline. */
struct Scanline {
    PixelRow frame, depth;
    /** Builds both rows of the scanline and leaves the depth row empty when the draw does not touch
     * depth. */
    Scanline(const Target &t, int y, bool need_depth = true)
        : frame(t.fpsm, t.fbp, t.fbw, y),
          depth(need_depth ? PixelRow(t.zpsm, t.zbp, t.fbw, y) : PixelRow()) {}
};

static_assert(std::endian::native == std::endian::little,
              "gs_draw 16-bit halfword VRAM access requires little-endian");

/** Views local memory as halfwords. */
inline uint16_t *vram16_ptr() {
    return reinterpret_cast<uint16_t *>(gs_vram);
}

/** Packs an RGBA pixel into the 16 bit format of five bits per color and one alpha bit. */
inline uint32_t pack_rgba16(uint32_t rgba) {
    return ((rgba >> 3) & 0x1Fu) | ((rgba >> 6) & 0x3E0u) | ((rgba >> 9) & 0x7C00u) |
           ((rgba >> 16) & 0x8000u);
}

/** Writes a pixel under the mask and shift of its location. */
inline void store_pixel(GsPixelLocation loc, uint32_t value) {
    auto &word = gs_vram[loc.word];
    word = (word & ~(loc.mask << loc.shift)) | ((value & loc.mask) << loc.shift);
}
} // namespace dfs::gs_draw
