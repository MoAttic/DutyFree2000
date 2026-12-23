// SPDX-License-Identifier: GPL-3.0-or-later
// The GS, stage A: the privileged registers, the register file of the packets, 4 MB of local memory
// with the page, block and column layout, the image moves in both directions, SIGNAL, FINISH and
// the vsync flags, and the GIF tag state machine. The drawing is in gs_draw.cpp behind the same
// register file and runs on the GPU through the renderer bridge. Local memory keeps the textures
// and the transfers, and a transfer that reads or writes pages a GPU target owns goes through
// gs_target_read and gs_target_write.
#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "shim.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <span>

uint64_t gs_reg[0x80];
uint32_t *gs_vram;
uint64_t gs_vram_gen = 1;
uint64_t gs_page_stamp[kGsPages];
uint64_t gs_write_clock = 1;

// The pages a rectangle of a buffer can touch, from the first page of its first row to the last
// page of its last row, so an unaligned or sparse span is only ever too wide, never too narrow.
GsPageSpan gs_rect_pages(int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0)
        return {};
    uint32_t pw = 64, ph = 32, pbw = bw;
    switch (psm) {
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S:
        ph = 64;
        break;
    case PSMT8:
        pw = 128;
        ph = 64;
        pbw = bw >> 1;
        break;
    case PSMCT32:
    case PSMCT24:
    case PSMZ32:
    case PSMZ24:
    case PSMT8H:
    case PSMT4HL:
    case PSMT4HH:
        break;
    default:
        pw = 128;
        ph = 128;
        pbw = bw >> 1;
        break;
    }
    const uint64_t first = uint64_t(y) / ph * pbw + uint64_t(x) / pw;
    const uint64_t last = uint64_t(y + h - 1) / ph * pbw + uint64_t(x + w - 1) / pw;
    const uint64_t lo = (uint64_t(bp) + first * 32) >> 5, hi = (uint64_t(bp) + last * 32 + 31) >> 5;
    if (hi - lo + 1 >= kGsPages)
        return {0, kGsPages};
    return {uint32_t(lo & (kGsPages - 1)), uint32_t(hi - lo + 1)};
}

void gs_vram_stamp(const GsPageSpan &span) {
    const uint64_t stamp = ++gs_write_clock;
    for (uint32_t i = 0; i < span.count; ++i)
        gs_page_stamp[(span.first + i) & (kGsPages - 1)] = stamp;
}

void gs_vram_mark_rect(int psm, uint32_t bp, uint32_t bw, int x, int y, int w, int h) {
    gs_vram_stamp(gs_rect_pages(psm, bp, bw, x, y, w, h));
}

void gs_vram_mark_all() {
    gs_vram_stamp({0, kGsPages});
}

uint64_t gs_span_stamp(const GsPageSpan &span) {
    uint64_t stamp = 0;
    for (uint32_t i = 0; i < span.count; ++i)
        stamp = std::max(stamp, gs_page_stamp[(span.first + i) & (kGsPages - 1)]);
    return stamp;
}
std::atomic<uint64_t> gs_csr{0};
uint64_t gs_imr = 0xFF00, gs_pmode, gs_smode1, gs_smode2, gs_dispfb[2], gs_display[2], gs_bgcolor,
         gs_extbuf;
uint64_t gs_prims_drawn, gs_prim_kinds[8], gs_vertices;

namespace {
/** What the guest thread sees of the privileged registers. Reads answer from here without waiting
 *  for the raster thread, which gets each write in packet order through the queue. */
struct GuestShadow {
    uint64_t pmode = 0, smode1 = 0, smode2 = 0, dispfb[2] = {}, display[2] = {}, bgcolor = 0;
    uint64_t imr = 0xFF00;
    uint32_t busdir = 0;
    std::map<uint32_t, uint64_t> other;  // registers nothing else models
    std::map<uint32_t, uint64_t> writes; // privileged offset to write count
} g_guest;
uint32_t g_field = 0; // fields shown, guest thread
std::atomic<uint64_t> g_siglblid{0};
std::array<uint64_t, std::size(gs_reg)> g_reg_writes{};
uint64_t g_gif_tags[4], g_transfers_in, g_transfers_out, g_signals, g_finishes;
uint64_t g_xfer_ns = 0, g_xfer_bytes = 0; // image moves of 256 bytes or more, raster thread

// ---- GIF state ----
struct Gif {
    bool active = false;
    uint32_t nloop = 0, left = 0, nreg = 0, flg = 0, ri = 0;
    bool eop = false;
    uint8_t regs[16];
    uint32_t reglist_half = 0;
    uint64_t reglist_pending = 0;
    float q = 1.0f;
    uint64_t tag_count = 0;
} g_gif;

// ---- the image move in progress ----
struct Xfer {
    bool active = false;
    int dir = 3;
    int psm = 0, bw = 0;
    uint32_t bp = 0;
    int sx = 0, sy = 0, dx = 0, dy = 0, rrw = 0, rrh = 0;
    int px = 0, py = 0; // position inside the rectangle
    uint32_t bytes_left = 0;
    uint8_t carry[4];
    int ncarry = 0;
    uint32_t nibble_pending = 0;
    bool have_nibble = false;
} g_x;
} // namespace

// Pixel addressing helpers are inline in gs/gs_state.h for hot rasterizer loops.

// ---- image moves ----
static void xfer_begin() {
    uint64_t bb = gs_reg[R_BITBLTBUF], pos = gs_reg[R_TRXPOS], rg = gs_reg[R_TRXREG],
             dir = gs_reg[R_TRXDIR] & 3;
    g_x = Xfer();
    g_x.dir = (int)dir;
    g_x.rrw = (int)(rg & 0xFFF);
    g_x.rrh = (int)((rg >> 32) & 0xFFF);
    if (!g_x.rrw)
        g_x.rrw = 4096;
    if (!g_x.rrh)
        g_x.rrh = 4096;
    if (dir == 0) {
        g_x.bp = (uint32_t)((bb >> 32) & 0x3FFF);
        g_x.bw = (int)((bb >> 48) & 63);
        g_x.psm = (int)((bb >> 56) & 63);
        g_x.dx = (int)((pos >> 32) & 0x7FF);
        g_x.dy = (int)((pos >> 48) & 0x7FF);
        g_x.active = true;
        ++g_transfers_in;
        // One stamp for the pages the whole move can touch, instead of one per pixel.
        if (g_x.dx + g_x.rrw > kGsCoordSpan || g_x.dy + g_x.rrh > kGsCoordSpan)
            gs_vram_mark_all();
        else
            gs_vram_mark_rect(g_x.psm, g_x.bp, static_cast<uint32_t>(g_x.bw), g_x.dx, g_x.dy,
                              g_x.rrw, g_x.rrh);
    } else if (dir == 1) {
        g_x.bp = (uint32_t)(bb & 0x3FFF);
        g_x.bw = (int)((bb >> 16) & 63);
        g_x.psm = (int)((bb >> 24) & 63);
        g_x.sx = (int)(pos & 0x7FF);
        g_x.sy = (int)((pos >> 16) & 0x7FF);
        g_x.active = true;
        ++g_transfers_out;
        gs_target_read({g_x.psm, g_x.bp, static_cast<uint32_t>(g_x.bw)}, g_x.sx, g_x.sy, g_x.rrw,
                       g_x.rrh);
    } else if (dir == 2) {
        ++gs_vram_gen;
        uint32_t sbp = (uint32_t)(bb & 0x3FFF), dbp = (uint32_t)((bb >> 32) & 0x3FFF);
        int sbw = (int)((bb >> 16) & 63), dbw = (int)((bb >> 48) & 63),
            spsm = (int)((bb >> 24) & 63), dpsm = (int)((bb >> 56) & 63);
        int sx = (int)(pos & 0x7FF), sy = (int)((pos >> 16) & 0x7FF),
            dx = (int)((pos >> 32) & 0x7FF), dy = (int)((pos >> 48) & 0x7FF);
        gs_target_read({spsm, sbp, static_cast<uint32_t>(sbw)}, sx, sy, g_x.rrw, g_x.rrh);
        for (int y = 0; y < g_x.rrh; ++y)
            for (int x = 0; x < g_x.rrw; ++x)
                gs_px_write(dpsm, dbp, dbw, (dx + x) & 2047, (dy + y) & 2047,
                            gs_px_read(spsm, sbp, sbw, (sx + x) & 2047, (sy + y) & 2047));
        gs_target_write({dpsm, dbp, static_cast<uint32_t>(dbw)}, dx, dy, g_x.rrw, g_x.rrh);
    }
}

static inline void xfer_put(uint32_t v) { // one pixel of the incoming stream
    if (g_x.py >= g_x.rrh)
        return;
    gs_px_store({g_x.psm, g_x.bp, static_cast<uint32_t>(g_x.bw)}, (g_x.dx + g_x.px) & 2047,
                (g_x.dy + g_x.py) & 2047, v);
    if (++g_x.px >= g_x.rrw) {
        g_x.px = 0;
        if (++g_x.py >= g_x.rrh)
            gs_target_write({g_x.psm, g_x.bp, static_cast<uint32_t>(g_x.bw)}, g_x.dx, g_x.dy,
                            g_x.rrw, g_x.rrh);
    }
}
static void xfer_data_body(const uint8_t *p, uint32_t n);
// Raster thread: image data into local memory. The time of the large moves is kept for the report.
static void xfer_data(const uint8_t *p, uint32_t n) {
    if (!g_x.active || g_x.dir != 0)
        return;
    if (n < 256) {
        xfer_data_body(p, n);
        return;
    }
    const auto began = std::chrono::steady_clock::now();
    xfer_data_body(p, n);
    g_xfer_ns += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           std::chrono::steady_clock::now() - began)
                                           .count());
    g_xfer_bytes += n;
}
/** Raster thread: moves the image words into local memory with no timing around them. */
static void xfer_data_body(const uint8_t *p, uint32_t n) {
    ++gs_vram_gen;
    uint32_t bits = gs_psm_bits(g_x.psm);
    uint32_t i = 0;
    if (bits == 32 && g_x.psm != PSMCT24 && g_x.psm != PSMZ24) {
        for (; i + 4 <= n; i += 4) {
            uint32_t v;
            std::memcpy(&v, p + i, 4);
            xfer_put(v);
        }
    } else if (g_x.psm == PSMCT24 || g_x.psm == PSMZ24) {
        for (; i < n; ++i) {
            g_x.carry[g_x.ncarry++] = p[i];
            if (g_x.ncarry == 3) {
                xfer_put(g_x.carry[0] | g_x.carry[1] << 8 | g_x.carry[2] << 16);
                g_x.ncarry = 0;
            }
        }
    } else if (bits == 16) {
        for (; i + 2 <= n; i += 2)
            xfer_put(p[i] | p[i + 1] << 8);
    } else if (bits == 8) {
        for (; i < n; ++i)
            xfer_put(p[i]);
    } else {
        for (; i < n; ++i) {
            xfer_put(p[i] & 15);
            xfer_put(p[i] >> 4);
        }
    }
}

// Reads of the local to host move, in the order the pixels were asked for.
uint32_t gs_read_fifo(uint8_t *dst, uint32_t n) {
    dfs::gs::drain(); // the raster thread has finished every draw the read depends on
    if (!g_x.active || g_x.dir != 1) {
        std::memset(dst, 0, n);
        return 0;
    }
    uint32_t o = 0;
    if (g_x.psm == PSMCT32) {
        while (o + 4 <= n && g_x.py < g_x.rrh) {
            const int y = (g_x.sy + g_x.py) & 2047;
            const uint32_t row_page = static_cast<uint32_t>(y >> 5) * static_cast<uint32_t>(g_x.bw);
            const uint8_t *bt_row = kGsBt32[(y & 31) >> 3];
            const uint32_t inblk_y =
                static_cast<uint32_t>(((y & 7) >> 1) << 4) + static_cast<uint32_t>((y & 1) << 1);
            const int take = std::min<int>(g_x.rrw - g_x.px, static_cast<int>((n - o) >> 2));
            for (int i = 0; i < take; ++i) {
                const int x = (g_x.sx + g_x.px + i) & 2047;
                const uint32_t blk = bt_row[(x & 63) >> 3] + g_x.bp +
                                     ((row_page + static_cast<uint32_t>(x >> 6)) << 5);
                const uint32_t inblk = inblk_y + (x & 1) + ((x & 6) << 1);
                const uint32_t v = gs_vram[((blk << 6) + inblk) & 0xFFFFFu];
                std::memcpy(dst + o, &v, 4);
                o += 4;
            }
            g_x.px += take;
            if (g_x.px >= g_x.rrw) {
                g_x.px = 0;
                ++g_x.py;
            }
        }
    } else if (g_x.psm == PSMCT16 || g_x.psm == PSMCT16S || g_x.psm == PSMZ16 ||
               g_x.psm == PSMZ16S) {
        const bool z = (g_x.psm & 0x30) == 0x30;
        const auto &blocks = (g_x.psm & 8) ? kGsBt16s : kGsBt16;
        while (o + 2 <= n && g_x.py < g_x.rrh) {
            const int y = (g_x.sy + g_x.py) & 2047;
            const uint32_t row_page = static_cast<uint32_t>(y >> 6) * static_cast<uint32_t>(g_x.bw);
            const uint8_t *bt_row = blocks[(y & 63) >> 3];
            const uint32_t inblk_y =
                static_cast<uint32_t>(((y & 7) >> 1) << 4) + static_cast<uint32_t>((y & 1) << 1);
            const int take = std::min<int>(g_x.rrw - g_x.px, static_cast<int>((n - o) >> 1));
            for (int i = 0; i < take; ++i) {
                const int x = (g_x.sx + g_x.px + i) & 2047;
                uint32_t blk = bt_row[(x & 63) >> 4] + g_x.bp +
                               ((row_page + static_cast<uint32_t>(x >> 6)) << 5);
                if (z)
                    blk ^= 24u;
                const uint32_t inblk = inblk_y + (x & 1) + ((x & 6) << 1);
                const uint16_t v = static_cast<uint16_t>(gs_vram[((blk << 6) + inblk) & 0xFFFFFu] >>
                                                         ((x & 8) * 2));
                std::memcpy(dst + o, &v, 2);
                o += 2;
            }
            g_x.px += take;
            if (g_x.px >= g_x.rrw) {
                g_x.px = 0;
                ++g_x.py;
            }
        }
    } else if (g_x.psm == PSMT8) {
        while (o < n && g_x.py < g_x.rrh) {
            const int y = (g_x.sy + g_x.py) & 2047;
            const uint32_t row_page =
                static_cast<uint32_t>(y >> 6) * static_cast<uint32_t>(g_x.bw >> 1);
            const uint8_t *bt_row = kGsBt32[(y & 63) >> 4];
            const auto &col_row = kGsColumns8[y & 15];
            const int take = std::min<int>(g_x.rrw - g_x.px, static_cast<int>(n - o));
            for (int i = 0; i < take; ++i) {
                const int x = (g_x.sx + g_x.px + i) & 2047;
                const uint32_t blk = bt_row[(x & 127) >> 4] + g_x.bp +
                                     ((row_page + static_cast<uint32_t>(x >> 7)) << 5);
                const GsColumnLane lane = col_row[x & 15];
                dst[o++] = static_cast<uint8_t>(
                    (gs_vram[((blk << 6) + lane.word) & 0xFFFFFu] >> lane.shift) & 255u);
            }
            g_x.px += take;
            if (g_x.px >= g_x.rrw) {
                g_x.px = 0;
                ++g_x.py;
            }
        }
    }
    if (o < n && g_x.py < g_x.rrh) {
        uint32_t bits = gs_psm_bits(g_x.psm);
        auto next = [&]() -> uint32_t {
            if (g_x.py >= g_x.rrh)
                return 0;
            uint32_t v = gs_px_read(g_x.psm, g_x.bp, g_x.bw, (g_x.sx + g_x.px) & 2047,
                                    (g_x.sy + g_x.py) & 2047);
            if (++g_x.px >= g_x.rrw) {
                g_x.px = 0;
                ++g_x.py;
            }
            return v;
        };
        while (o < n && g_x.py < g_x.rrh) {
            if (g_x.psm == PSMCT24 || g_x.psm == PSMZ24) {
                uint32_t v = next();
                for (int k = 0; k < 3 && o < n; ++k)
                    dst[o++] = (uint8_t)(v >> (8 * k));
            } else if (bits == 32) {
                uint32_t v = next();
                for (int k = 0; k < 4 && o < n; ++k)
                    dst[o++] = (uint8_t)(v >> (8 * k));
            } else if (bits == 16) {
                uint32_t v = next();
                dst[o++] = (uint8_t)v;
                if (o < n)
                    dst[o++] = (uint8_t)(v >> 8);
            } else if (bits == 8)
                dst[o++] = (uint8_t)next();
            else {
                uint32_t a = next();
                uint32_t b = next();
                dst[o++] = (uint8_t)(a | b << 4);
            }
        }
    }
    if (o < n)
        std::memset(dst + o, 0, n - o);
    if (g_x.py >= g_x.rrh)
        g_x.active = false;
    return o;
}

// ---- register writes ----
static void gs_reg_write(int r, uint64_t v) {
    if (r < 0 || r >= 0x80)
        return;
    ++g_reg_writes[r];
    switch (r) {
    case R_XYZF2:
    case R_XYZ2:
        gs_reg[r] = v;
        ++gs_vertices;
        draw_vertex_kick(r, true);
        return;
    case R_XYZF3:
    case R_XYZ3:
        gs_reg[r] = v;
        draw_vertex_kick(r, false);
        return;
    case R_PRIM:
        gs_reg[r] = v;
        draw_prim_changed();
        return;
    case R_TRXDIR:
        gs_reg[r] = v;
        xfer_begin();
        return;
    case R_HWREG: {
        uint8_t b[8];
        std::memcpy(b, &v, 8);
        xfer_data(b, 8);
        return;
    }
    case R_SIGNAL: {
        // the mask is the high half of this write
        const uint64_t old = g_siglblid.load(std::memory_order_relaxed);
        uint32_t id = (uint32_t)v, msk = (uint32_t)(v >> 32);
        g_siglblid.store((old & ~(uint64_t)msk & 0xFFFFFFFFu) | (id & msk) |
                             (old & 0xFFFFFFFF00000000ull),
                         std::memory_order_relaxed);
        gs_reg[r] = v;
        ++g_signals;
        gs_csr.fetch_or(1);
        if (!(gs_imr & 0x100))
            dfs::gs::raise_interrupts(1);
        return;
    }
    case R_FINISH:
        gs_reg[r] = v;
        ++g_finishes;
        gs_csr.fetch_or(2);
        if (!(gs_imr & 0x200))
            dfs::gs::raise_interrupts(2);
        return;
    case R_LABEL: {
        const uint64_t old = g_siglblid.load(std::memory_order_relaxed);
        uint32_t id = (uint32_t)v, msk = (uint32_t)(v >> 32);
        g_siglblid.store((old & 0xFFFFFFFFull) |
                             ((uint64_t)(((old >> 32) & ~(uint64_t)msk) | (id & msk)) << 32),
                         std::memory_order_relaxed);
        gs_reg[r] = v;
        return;
    }
    case R_NATIVE_DRAW:
        gs_reg[r] = v;
        draw_native_id(v);
        return;
    case R_TEXFLUSH:
        return; // Texture reads use GS memory directly.
    case R_TEX0_1:
    case R_TEX0_2:
        gs_reg[r] = v;
        draw_tex0_written(r == R_TEX0_2, v);
        return;
    default:
        gs_reg[r] = v;
        return;
    }
}

static void gif_packed(int desc, const uint8_t *q) {
    uint64_t lo, hi;
    std::memcpy(&lo, q, 8);
    std::memcpy(&hi, q + 8, 8);
    switch (desc) {
    case 0:
        gs_reg_write(R_PRIM, lo & 0x7FF);
        break;
    case 1: {
        uint32_t r = q[0], g = q[4], b = q[8], a = q[12];
        uint32_t qv;
        std::memcpy(&qv, &g_gif.q, 4);
        gs_reg_write(R_RGBAQ, (uint64_t)(r | g << 8 | b << 16 | a << 24) | (uint64_t)qv << 32);
        break;
    }
    case 2: {
        uint32_t qv;
        std::memcpy(&qv, q + 8, 4);
        std::memcpy(&g_gif.q, q + 8, 4);
        gs_reg_write(R_ST, lo);
        (void)qv;
        break;
    }
    case 3:
        gs_reg_write(R_UV, (lo & 0x3FFF) | ((lo >> 32 & 0x3FFF) << 16));
        break;
    case 4:
    case 0xc: {
        uint64_t x = lo & 0xFFFF, y = (lo >> 32) & 0xFFFF, z = (hi >> 4) & 0xFFFFFF,
                 f = (hi >> 36) & 0xFF;
        bool adc = (hi >> 47) & 1;
        gs_reg_write((desc == 4 && !adc) ? R_XYZF2 : R_XYZF3, x | y << 16 | z << 32 | f << 56);
        break;
    }
    case 5:
    case 0xd: {
        uint64_t x = lo & 0xFFFF, y = (lo >> 32) & 0xFFFF, z = hi & 0xFFFFFFFFu;
        bool adc = (hi >> 47) & 1;
        gs_reg_write((desc == 5 && !adc) ? R_XYZ2 : R_XYZ3, x | y << 16 | z << 32);
        break;
    }
    case 0xa:
        gs_reg_write(R_FOG, ((hi >> 36) & 0xFF) << 56);
        break;
    case 0xe:
        gs_reg_write((int)(hi & 0xFF), lo);
        break;
    case 0xf:
        break;
    default:
        gs_reg_write(desc, lo);
        break;
    }
}

/** Raster thread: decodes the GIF stream and runs its register writes. */
static void raster_gif(const uint8_t *p, uint32_t nqw, int) {
    for (uint32_t i = 0; i < nqw; ++i, p += 16) {
        if (!g_gif.active) {
            uint64_t lo, hi;
            std::memcpy(&lo, p, 8);
            std::memcpy(&hi, p + 8, 8);
            g_gif.nloop = (uint32_t)(lo & 0x7FFF);
            g_gif.eop = (lo >> 15) & 1;
            bool pre = (lo >> 46) & 1;
            uint32_t prim = (uint32_t)((lo >> 47) & 0x7FF);
            g_gif.flg = (uint32_t)((lo >> 58) & 3);
            g_gif.nreg = (uint32_t)(lo >> 60);
            if (!g_gif.nreg)
                g_gif.nreg = 16;
            for (int k = 0; k < 16; ++k)
                g_gif.regs[k] = (uint8_t)((hi >> (4 * k)) & 15);
            ++g_gif.tag_count;
            ++g_gif_tags[g_gif.flg & 3];
            g_gif.ri = 0;
            g_gif.left = g_gif.nloop;
            g_gif.reglist_half = 0;
            if (pre && g_gif.flg == 0)
                gs_reg_write(R_PRIM, prim);
            g_gif.active = g_gif.nloop > 0;
            continue;
        }
        if (g_gif.flg == 0) {
            gif_packed(g_gif.regs[g_gif.ri], p);
            if (++g_gif.ri >= g_gif.nreg) {
                g_gif.ri = 0;
                if (--g_gif.left == 0)
                    g_gif.active = false;
            }
        } else if (g_gif.flg == 1) {
            for (int h = 0; h < 2 && g_gif.active; ++h) {
                uint64_t v;
                std::memcpy(&v, p + 8 * h, 8);
                gs_reg_write(g_gif.regs[g_gif.ri], v);
                if (++g_gif.ri >= g_gif.nreg) {
                    g_gif.ri = 0;
                    if (--g_gif.left == 0)
                        g_gif.active = false;
                }
            }
        } else { // IMAGE (2), and 3 which the GS takes as an image too
            const uint32_t count = std::min(g_gif.left, nqw - i);
            xfer_data(p, count * 16);
            g_gif.left -= count;
            g_gif.active = g_gif.left != 0;
            i += count - 1;
            p += (count - 1) * 16;
        }
    }
}

/** Guest thread: queues a GIF packet stream for the raster thread to decode in order. */
void gif_write(const uint8_t *p, uint32_t nqw, int path) {
    dfs::gs::push_gif({p, static_cast<size_t>(nqw) * 16}, path);
}
uint32_t gif_stat() {
    return (g_guest.busdir ? 0x1000u : 0u);
}

// ---- the privileged window ----
// The offsets of the privileged registers in their window.
static constexpr uint32_t kPrivPmode = 0x0000, kPrivSmode1 = 0x0010, kPrivSmode2 = 0x0020,
                          kPrivDispfb1 = 0x0070, kPrivDisplay1 = 0x0080, kPrivDispfb2 = 0x0090,
                          kPrivDisplay2 = 0x00a0, kPrivBgcolor = 0x00e0, kPrivCsr = 0x1000,
                          kPrivImr = 0x1010, kPrivBusdir = 0x1040, kPrivSiglblid = 0x1080;
// The event bits of the CSR, which a write of one clears.
static constexpr uint64_t kCsrEventBits = 0x1F;

/** Raster thread: applies a privileged write in packet order. */
static void raster_priv(uint32_t off, uint64_t v) {
    switch (off) {
    case kPrivPmode:
        gs_pmode = v;
        return;
    case kPrivSmode1:
        gs_smode1 = v;
        return;
    case kPrivSmode2:
        gs_smode2 = v;
        return;
    case kPrivDispfb1:
        gs_dispfb[0] = v;
        return;
    case kPrivDisplay1:
        gs_display[0] = v;
        return;
    case kPrivDispfb2:
        gs_dispfb[1] = v;
        return;
    case kPrivDisplay2:
        gs_display[1] = v;
        return;
    case kPrivBgcolor:
        gs_bgcolor = v;
        return;
    case kPrivCsr:
        if (v & 0x100) {
            gs_csr.store(0);
            std::memset(gs_reg, 0, sizeof gs_reg);
            g_gif = Gif();
            g_x = Xfer();
            dfs::renderer::gs_gpu_reset();
        }
        gs_csr.fetch_and(~(v & kCsrEventBits));
        return;
    case kPrivImr:
        gs_imr = v;
        return;
    case kPrivSiglblid:
        g_siglblid.store(v, std::memory_order_relaxed);
        return;
    default:
        return;
    }
}

/** Raster thread: names the displayed field to the bridge, which ends the field on the GPU, and
 * publishes the display with the size the guest drew it at. */
static void raster_present(uint64_t) {
    dfs::renderer::GsDisplay shown;
    dfs::sys::GpuDisplay display;
    if (!gs_display_decode(shown) || !dfs::renderer::gs_gpu_present(shown, display))
        return;
    dfs::gs::publish_frame(display, shown.width, shown.fields ? shown.height * 2 : shown.height);
}

/** Allocates local memory and starts the raster thread that owns it. */
void gs_init() {
    if (gs_vram) {
        dfs::gs::stop();
        std::free(gs_vram);
    }
    gs_vram = (uint32_t *)std::calloc(1u << 20, 4);
    ++gs_vram_gen;
    gs_vram_mark_all();
    dfs::renderer::gs_gpu_reset();
    dfs::gs::set_sink({raster_gif, raster_priv, raster_present});
    dfs::gs::start();
}
/** Answers a read of a privileged register from the guest shadow without waiting on the raster. */
uint64_t gs_priv_read(uint32_t off) {
    switch (off) {
    case kPrivPmode:
        return g_guest.pmode;
    case kPrivSmode1:
        return g_guest.smode1;
    case kPrivSmode2:
        return g_guest.smode2;
    case kPrivDispfb1:
        return g_guest.dispfb[0];
    case kPrivDisplay1:
        return g_guest.display[0];
    case kPrivDispfb2:
        return g_guest.dispfb[1];
    case kPrivDisplay2:
        return g_guest.display[1];
    case kPrivBgcolor:
        return g_guest.bgcolor;
    case kPrivCsr: {
        uint64_t v = (gs_csr.load() & kCsrEventBits) |
                     (((k_vblank_count() & 1) ? 1ull : 0ull) << 13) | (2ull << 14) |
                     (0x1Bull << 16) | (0x55ull << 24);
        return v;
    }
    case kPrivImr:
        return g_guest.imr;
    case kPrivBusdir:
        return g_guest.busdir;
    case kPrivSiglblid:
        return g_siglblid.load(std::memory_order_relaxed);
    default:
        break;
    }
    auto it = g_guest.other.find(off);
    return it == g_guest.other.end() ? 0 : it->second;
}
/** Updates the guest shadow of a privileged register and queues the write for the raster thread. */
void gs_priv_write(uint32_t off, uint64_t v) {
    ++g_guest.writes[off];
    switch (off) {
    case kPrivPmode:
        g_guest.pmode = v;
        break;
    case kPrivSmode1:
        g_guest.smode1 = v;
        break;
    case kPrivSmode2:
        g_guest.smode2 = v;
        break;
    case kPrivDispfb1:
        g_guest.dispfb[0] = v;
        break;
    case kPrivDisplay1:
        g_guest.display[0] = v;
        break;
    case kPrivDispfb2:
        g_guest.dispfb[1] = v;
        break;
    case kPrivDisplay2:
        g_guest.display[1] = v;
        break;
    case kPrivBgcolor:
        g_guest.bgcolor = v;
        break;
    case kPrivImr:
        g_guest.imr = v;
        break;
    case kPrivBusdir:
        g_guest.busdir = (uint32_t)v & 1;
        return;
    case kPrivCsr:
    case kPrivSiglblid:
        break;
    default:
        g_guest.other[off] = v;
        return;
    }
    dfs::gs::push_priv(off, v);
}
void gs_vblank(bool display) {
    gs_csr.fetch_or(8);
    if (!(g_guest.imr & 0x800))
        k_intc_raise(0);
    if (!display)
        return;
    // The frame the raster thread finished since the last field goes to the host, then this
    // field's readout is queued behind its packets.
    ++g_field;
    dfs::gs::take_frame([](const dfs::sys::GpuDisplay &display, int w, int h) {
        dfs::renderer::submit(k_vblank_count(), {display, {w, h}});
    });
    dfs::gs::push_present(g_field);
}

void gs_stats(FILE *f) {
    // A failure report can run before the raster thread ever started, so it has nothing to wait on.
    if (dfs::gs::running())
        dfs::gs::drain();
    dfs::gs::write_stats(f);
    std::fprintf(f, "gs raster: image moves %llu bytes in %llu ms\n",
                 (unsigned long long)g_xfer_bytes, (unsigned long long)(g_xfer_ns / 1000000));
    draw_report(f);
    std::fprintf(f,
                 "gs: tags packed %llu reglist %llu image %llu, vertices %llu, prims drawn %llu, "
                 "in %llu out %llu, signals %llu finishes %llu\n",
                 (unsigned long long)g_gif_tags[0], (unsigned long long)g_gif_tags[1],
                 (unsigned long long)(g_gif_tags[2] + g_gif_tags[3]),
                 (unsigned long long)gs_vertices, (unsigned long long)gs_prims_drawn,
                 (unsigned long long)g_transfers_in, (unsigned long long)g_transfers_out,
                 (unsigned long long)g_signals, (unsigned long long)g_finishes);
    std::fprintf(f,
                 "gs: pmode %016llx smode2 %016llx dispfb1 %016llx display1 %016llx dispfb2 "
                 "%016llx display2 %016llx bgcolor %016llx\n",
                 (unsigned long long)gs_pmode, (unsigned long long)gs_smode2,
                 (unsigned long long)gs_dispfb[0], (unsigned long long)gs_display[0],
                 (unsigned long long)gs_dispfb[1], (unsigned long long)gs_display[1],
                 (unsigned long long)gs_bgcolor);
    std::fprintf(f, "gs: privileged writes:");
    for (auto &kv : g_guest.writes)
        std::fprintf(f, " %04x x%llu", kv.first, (unsigned long long)kv.second);
    std::fprintf(f, "\ngs: register writes:");
    for (unsigned r = 0; r < g_reg_writes.size(); ++r)
        if (g_reg_writes[r])
            std::fprintf(f, " %02x x%llu", r, (unsigned long long)g_reg_writes[r]);
    std::fprintf(f, "\n");
}
