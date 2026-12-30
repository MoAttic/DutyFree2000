// SPDX-License-Identifier: GPL-3.0-or-later
// The GS, stage A: the privileged registers, the register file of the packets, 4 MB of local memory
// with the page, block and column layout, the image moves in both directions, SIGNAL, FINISH and
// the vsync flags, and the GIF tag state machine. The drawing is in gs_draw.cpp behind the same
// register file and runs on the GPU through the renderer bridge. Local memory keeps the textures
// and the transfers, and a transfer that reads or writes pages a GPU target owns goes through
// gs_target_read and gs_target_write.
#include "ee/guest_parts.h"
#include "gs/gs_draw_fields.h"
#include "gs/gs_queue.h"
#include "gs/gs_state.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "shim.h"
#include "sys/sys_report.h"
#include "sys/sys_watch.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <span>

namespace fields = dfs::gs_draw;
using fields::Field;
using fields::field_of;

constexpr uint64_t kGsImrReset = 0xFF00;

uint64_t gs_reg[kGsRegCount];
uint32_t *gs_vram;
uint64_t gs_vram_gen = 1;
uint64_t gs_page_stamp[kGsPages];
uint64_t gs_write_clock = 1;

/** Returns the pages a rectangle of a buffer can touch, from the first page of its first row to the
 *  last page of its last row, so an unaligned or sparse span is only ever too wide, never too
 *  narrow. */
GsPageSpan gs_rect_pages(const GsBuffer &buffer, const GsRect &rect) {
    if (rect.w <= 0 || rect.h <= 0) {
        return {};
    }
    const GsPageShape &shape = gs_shape(gs_layout_of(buffer.psm));
    const uint64_t pages_wide = buffer.bw >> shape.width_shift;
    const auto page_of = [&](int x, int y) {
        return (uint64_t(y) >> shape.page_y) * pages_wide + (uint64_t(x) >> shape.page_x);
    };
    const uint64_t first = page_of(rect.x, rect.y);
    const uint64_t last = page_of(rect.x + rect.w - 1, rect.y + rect.h - 1);
    const uint64_t lo = (uint64_t(buffer.bp) + first * kGsPageBlocks) >> kGsPageBlockShift;
    const uint64_t hi =
        (uint64_t(buffer.bp) + last * kGsPageBlocks + (kGsPageBlocks - 1)) >> kGsPageBlockShift;
    if (hi - lo + 1 >= kGsPages) {
        return {0, kGsPages};
    }
    return {uint32_t(lo & (kGsPages - 1)), uint32_t(hi - lo + 1)};
}

/** Stamps every page of a span with the next write clock value. */
void gs_vram_stamp(const GsPageSpan &span) {
    const uint64_t stamp = ++gs_write_clock;
    for (uint32_t i = 0; i < span.count; ++i) {
        gs_page_stamp[(span.first + i) & (kGsPages - 1)] = stamp;
    }
}

/** Stamps the pages a rectangle of a buffer can touch. */
void gs_vram_mark_rect(const GsBuffer &buffer, const GsRect &rect) {
    gs_vram_stamp(gs_rect_pages(buffer, rect));
}

/** Stamps the pages of a range of bytes. */
void gs_vram_replaced(size_t from, size_t count) {
    constexpr size_t page_bytes = kGsVramWords * sizeof(uint32_t) / kGsPages;
    if (count == 0) {
        return;
    }
    const size_t first = from / page_bytes, last = (from + count - 1) / page_bytes;
    ++gs_vram_gen;
    gs_vram_stamp({static_cast<uint32_t>(first), static_cast<uint32_t>(last - first + 1)});
}

/** Stamps every page of local memory. */
void gs_vram_mark_all() {
    gs_vram_stamp({0, kGsPages});
}

/** Returns the newest write stamp over the pages of a span. */
uint64_t gs_span_stamp(const GsPageSpan &span) {
    uint64_t stamp = 0;
    for (uint32_t i = 0; i < span.count; ++i) {
        stamp = std::max(stamp, gs_page_stamp[(span.first + i) & (kGsPages - 1)]);
    }
    return stamp;
}
std::atomic<uint64_t> gs_csr{0};
uint64_t gs_imr = kGsImrReset, gs_pmode, gs_smode1, gs_smode2, gs_dispfb[2], gs_display[2],
         gs_bgcolor, gs_extbuf;
uint64_t gs_prims_drawn, gs_prim_kinds[kGsPrimKinds], gs_vertices;

namespace {
// The sizes of the GIF tag state and of the image move state.
constexpr int kGifFlagCount = 4;
constexpr int kGifRegSlots = 16;
constexpr int kXferCarryBytes = 4;
constexpr uint32_t kTimedMoveBytes = 256;
constexpr uint64_t kNanosPerMilli = 1000000;

/** What the guest thread sees of the privileged registers. Reads answer from here without waiting
 *  for the raster thread, which gets each write in packet order through the queue. */
struct GuestShadow {
    uint64_t pmode = 0, smode1 = 0, smode2 = 0, dispfb[2] = {}, display[2] = {}, bgcolor = 0;
    uint64_t imr = kGsImrReset;
    uint32_t busdir = 0;
    std::map<uint32_t, uint64_t> other;  // registers nothing else models
    std::map<uint32_t, uint64_t> writes; // privileged offset to write count
} g_guest;
uint32_t g_field = 0;    // fields shown, guest thread
bool g_lockstep = false; // the guest reads the event bits only after the raster thread caught up
std::atomic<uint64_t> g_siglblid{0};
std::array<uint64_t, kGsRegCount> g_reg_writes{};
uint64_t g_gif_tags[kGifFlagCount], g_transfers_in, g_transfers_out, g_signals, g_finishes;
uint64_t g_xfer_ns = 0, g_xfer_bytes = 0; // image moves of 256 bytes or more, raster thread

// ---- GIF state ----
/** The GIF tag state machine: the tag being unpacked and how far its loops have run. */
struct Gif {
    bool active = false;
    uint32_t nloop = 0, left = 0, nreg = 0, flg = 0, ri = 0;
    bool eop = false;
    uint8_t regs[kGifRegSlots];
    uint32_t reglist_half = 0;
    uint64_t reglist_pending = 0;
    float q = 1.0f;
    uint64_t tag_count = 0;
} g_gif;

/** The directions of an image move that TRXDIR names. */
enum XferDir { kDirHostToLocal = 0, kDirLocalToHost = 1, kDirLocalToLocal = 2, kDirIdle = 3 };

// ---- the image move in progress ----
/** The image move in progress: its buffer, its rectangle and the position inside it. */
struct Xfer {
    bool active = false;
    int dir = kDirIdle;
    int psm = 0, bw = 0;
    uint32_t bp = 0;
    int sx = 0, sy = 0, dx = 0, dy = 0, rrw = 0, rrh = 0;
    int px = 0, py = 0; // position inside the rectangle
    uint32_t bytes_left = 0;
    uint8_t carry[kXferCarryBytes];
    int ncarry = 0;
    uint32_t nibble_pending = 0;
    bool have_nibble = false;
} g_x;

/** The fields of one buffer end of BITBLTBUF. */
struct BitbltSide {
    Field bp, bw, psm;
};
constexpr BitbltSide kBbSource = {{0, 14}, {16, 6}, {24, 6}};
constexpr BitbltSide kBbDest = {{32, 14}, {48, 6}, {56, 6}};
/** The fields of one corner of TRXPOS. */
struct PosSide {
    Field x, y;
};
constexpr PosSide kPosSource = {{0, 11}, {16, 11}};
constexpr PosSide kPosDest = {{32, 11}, {48, 11}};
constexpr Field kRegWidth = {0, 12};
constexpr Field kRegHeight = {32, 12};
constexpr Field kTrxdirDir = {0, 2};
constexpr int kTrxSpanMax = 4096;
constexpr int kCoordMask = kGsCoordSpan - 1;

// The sizes of a pixel in the image streams, in bytes and bits.
constexpr uint32_t kWordBytes = sizeof(uint32_t);
constexpr uint32_t kHalfBytes = sizeof(uint16_t);
constexpr uint32_t kPackedPixelBytes = 3;
constexpr uint32_t kByteBits = 8;
constexpr uint32_t kNibbleMask = 15;
constexpr uint32_t kNibbleBits = 4;
} // namespace

// Pixel addressing helpers are inline in gs/gs_state.h for hot rasterizer loops.

// ---- image moves ----
/** Decodes one end of BITBLTBUF into the buffer it names. */
static GsBuffer bitblt_buffer(uint64_t bb, const BitbltSide &side) {
    return {static_cast<int>(field_of(bb, side.psm)), static_cast<uint32_t>(field_of(bb, side.bp)),
            static_cast<uint32_t>(field_of(bb, side.bw))};
}

/** A pixel position that TRXPOS names. */
struct Corner {
    int x, y;
};

/** Decodes one corner of TRXPOS. */
static Corner corner_of(uint64_t pos, const PosSide &side) {
    return {static_cast<int>(field_of(pos, side.x)), static_cast<int>(field_of(pos, side.y))};
}

/** Returns the buffer the image move in progress addresses. */
static GsBuffer xfer_buffer() {
    return {g_x.psm, g_x.bp, static_cast<uint32_t>(g_x.bw)};
}

/** Raster thread: starts a move of image data from the host into local memory. */
static void xfer_begin_in(uint64_t bb, uint64_t pos) {
    const GsBuffer dst = bitblt_buffer(bb, kBbDest);
    const Corner to = corner_of(pos, kPosDest);
    g_x.bp = dst.bp;
    g_x.bw = static_cast<int>(dst.bw);
    g_x.psm = dst.psm;
    g_x.dx = to.x;
    g_x.dy = to.y;
    g_x.active = true;
    ++g_transfers_in;
    // One stamp for the pages the whole move can touch, instead of one per pixel.
    if (g_x.dx + g_x.rrw > kGsCoordSpan || g_x.dy + g_x.rrh > kGsCoordSpan) {
        gs_vram_mark_all();
    } else {
        gs_vram_mark_rect(dst, {g_x.dx, g_x.dy, g_x.rrw, g_x.rrh});
    }
}

/** Raster thread: starts a move of image data from local memory to the host. */
static void xfer_begin_out(uint64_t bb, uint64_t pos) {
    const GsBuffer src = bitblt_buffer(bb, kBbSource);
    const Corner from = corner_of(pos, kPosSource);
    g_x.bp = src.bp;
    g_x.bw = static_cast<int>(src.bw);
    g_x.psm = src.psm;
    g_x.sx = from.x;
    g_x.sy = from.y;
    g_x.active = true;
    ++g_transfers_out;
    gs_target_read(src, g_x.sx, g_x.sy, g_x.rrw, g_x.rrh);
}

/** Raster thread: runs a move of a rectangle from one place of local memory to another. */
static void xfer_copy(uint64_t bb, uint64_t pos) {
    ++gs_vram_gen;
    const GsBuffer src = bitblt_buffer(bb, kBbSource);
    const GsBuffer dst = bitblt_buffer(bb, kBbDest);
    const Corner from = corner_of(pos, kPosSource);
    const Corner to = corner_of(pos, kPosDest);
    gs_target_read(src, from.x, from.y, g_x.rrw, g_x.rrh);
    for (int y = 0; y < g_x.rrh; ++y) {
        for (int x = 0; x < g_x.rrw; ++x) {
            gs_px_write(dst, (to.x + x) & kCoordMask, (to.y + y) & kCoordMask,
                        gs_px_read(src.psm, src.bp, src.bw, (from.x + x) & kCoordMask,
                                   (from.y + y) & kCoordMask));
        }
    }
    gs_target_write(dst, to.x, to.y, g_x.rrw, g_x.rrh);
}

/** Raster thread: starts the image move that a write of TRXDIR names. */
static void xfer_begin() {
    const uint64_t bb = gs_reg[R_BITBLTBUF], pos = gs_reg[R_TRXPOS], rg = gs_reg[R_TRXREG];
    const uint64_t dir = field_of(gs_reg[R_TRXDIR], kTrxdirDir);
    g_x = Xfer();
    g_x.dir = static_cast<int>(dir);
    g_x.rrw = static_cast<int>(field_of(rg, kRegWidth));
    g_x.rrh = static_cast<int>(field_of(rg, kRegHeight));
    if (!g_x.rrw) {
        g_x.rrw = kTrxSpanMax;
    }
    if (!g_x.rrh) {
        g_x.rrh = kTrxSpanMax;
    }
    if (dir == kDirHostToLocal) {
        xfer_begin_in(bb, pos);
    } else if (dir == kDirLocalToHost) {
        xfer_begin_out(bb, pos);
    } else if (dir == kDirLocalToLocal) {
        xfer_copy(bb, pos);
    }
}

/** Raster thread: stores one pixel of the incoming stream and ends the move at its last pixel. */
static inline void xfer_put(uint32_t v) {
    if (g_x.py >= g_x.rrh) {
        return;
    }
    gs_px_store(xfer_buffer(), (g_x.dx + g_x.px) & kCoordMask, (g_x.dy + g_x.py) & kCoordMask, v);
    if (++g_x.px >= g_x.rrw) {
        g_x.px = 0;
        if (++g_x.py >= g_x.rrh) {
            gs_target_write(xfer_buffer(), g_x.dx, g_x.dy, g_x.rrw, g_x.rrh);
        }
    }
}

/** Raster thread: feeds a stream of 32 bit pixels. */
static void xfer_put_words32(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i + kWordBytes <= n; i += kWordBytes) {
        uint32_t v;
        std::memcpy(&v, p + i, sizeof v);
        xfer_put(v);
    }
}

/** Raster thread: feeds a stream of 24 bit pixels, keeping the bytes of a split pixel. */
static void xfer_put_packed24(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        g_x.carry[g_x.ncarry++] = p[i];
        if (g_x.ncarry == static_cast<int>(kPackedPixelBytes)) {
            xfer_put(static_cast<uint32_t>(g_x.carry[0]) |
                     static_cast<uint32_t>(g_x.carry[1]) << kByteBits |
                     static_cast<uint32_t>(g_x.carry[2]) << (2 * kByteBits));
            g_x.ncarry = 0;
        }
    }
}

/** Raster thread: feeds a stream of 16 bit pixels. */
static void xfer_put_halves(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i + kHalfBytes <= n; i += kHalfBytes) {
        xfer_put(static_cast<uint32_t>(p[i]) | static_cast<uint32_t>(p[i + 1]) << kByteBits);
    }
}

/** Raster thread: feeds a stream of 8 bit pixels. */
static void xfer_put_bytes(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        xfer_put(p[i]);
    }
}

/** Raster thread: feeds a stream of 4 bit pixels, the low nibble of each byte first. */
static void xfer_put_nibbles(const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        xfer_put(p[i] & kNibbleMask);
        xfer_put(p[i] >> kNibbleBits);
    }
}

/** Raster thread: moves the image words into local memory with no timing around them. */
static void xfer_data_body(const uint8_t *p, uint32_t n) {
    ++gs_vram_gen;
    if (g_x.psm == PSMCT24 || g_x.psm == PSMZ24) {
        xfer_put_packed24(p, n);
        return;
    }
    switch (gs_psm_bits(g_x.psm)) {
    case kGsBits32:
        xfer_put_words32(p, n);
        break;
    case kGsBits16:
        xfer_put_halves(p, n);
        break;
    case kGsBits8:
        xfer_put_bytes(p, n);
        break;
    default:
        xfer_put_nibbles(p, n);
        break;
    }
}

/** Raster thread: image data into local memory. The time of the large moves is kept for the
 *  report. */
static void xfer_data(const uint8_t *p, uint32_t n) {
    if (!g_x.active || g_x.dir != kDirHostToLocal) {
        return;
    }
    if (n < kTimedMoveBytes) {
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

/** Steps the image move forward by take pixels along its row, and to the next row at the end. */
static void xfer_advance(int take) {
    g_x.px += take;
    if (g_x.px >= g_x.rrw) {
        g_x.px = 0;
        ++g_x.py;
    }
}

/** Returns the scanline of the local to host move that is being read. */
static int fifo_line() {
    return (g_x.sy + g_x.py) & kCoordMask;
}

/** Returns the column i pixels along the row of the local to host move that is being read. */
static int fifo_column(int i) {
    return (g_x.sx + g_x.px + i) & kCoordMask;
}

/** Returns the bytes one pixel takes in the row reader, or 0 for a format it does not read. */
static uint32_t fifo_unit(int psm) {
    switch (psm) {
    case PSMCT32:
        return kWordBytes;
    case PSMCT16:
    case PSMCT16S:
    case PSMZ16:
    case PSMZ16S:
        return kHalfBytes;
    case PSMT8:
        return 1;
    default:
        return 0;
    }
}

/** Raster thread: reads whole rows of a move into dst a pixel of unit bytes at a time, with the
 *  page and block terms of each row worked out once, and returns the bytes written. */
static uint32_t fifo_read_rows(uint8_t *dst, uint32_t n, uint32_t unit) {
    const GsLayout layout = gs_layout_of(g_x.psm);
    const GsPageShape &shape = gs_shape(layout);
    const uint32_t swizzle = gs_is_z(g_x.psm) ? kGsZBlockXor : 0u;
    uint32_t o = 0;
    while (o + unit <= n && g_x.py < g_x.rrh) {
        const int y = fifo_line();
        const uint32_t row_page = gs_row_page(shape, static_cast<uint32_t>(g_x.bw), y);
        const uint8_t *block_row = gs_order_row(layout, g_x.psm, y);
        const int take = std::min<int>(g_x.rrw - g_x.px, static_cast<int>((n - o) / unit));
        for (int i = 0; i < take; ++i) {
            const int x = fifo_column(i);
            const uint32_t blk = gs_row_block(shape, block_row, row_page, g_x.bp, x) ^ swizzle;
            const GsLane lane = gs_lane(layout, g_x.psm, x, y);
            const uint32_t v = (gs_vram[gs_word_of(blk, lane.word)] >> lane.shift) & lane.mask;
            std::memcpy(dst + o, &v, unit);
            o += unit;
        }
        xfer_advance(take);
    }
    return o;
}

/** Raster thread: reads the next pixel of the local to host move, or 0 once its rectangle ended. */
static uint32_t fifo_next_pixel() {
    if (g_x.py >= g_x.rrh) {
        return 0;
    }
    const uint32_t v =
        gs_px_read(g_x.psm, g_x.bp, static_cast<uint32_t>(g_x.bw), fifo_column(0), fifo_line());
    xfer_advance(1);
    return v;
}

/** Returns the bytes one pixel adds to the stream, where a 4 bit pair shares one byte. */
static uint32_t fifo_pixel_bytes(int psm) {
    if (psm == PSMCT24 || psm == PSMZ24) {
        return kPackedPixelBytes;
    }
    return std::max(gs_psm_bits(psm) / kByteBits, 1u);
}

/** Raster thread: reads one pixel, or one pair of 4 bit pixels, into dst at o and returns the new
 * o, never writing past n. */
static uint32_t fifo_store_pixel(uint8_t *dst, uint32_t n, uint32_t o) {
    uint32_t v = fifo_next_pixel();
    if (gs_psm_bits(g_x.psm) == kGsBits4) {
        v |= fifo_next_pixel() << kNibbleBits;
    }
    const uint32_t bytes = fifo_pixel_bytes(g_x.psm);
    for (uint32_t k = 0; k < bytes && o < n; ++k) {
        dst[o++] = static_cast<uint8_t>(v >> (kByteBits * k));
    }
    return o;
}

/** Raster thread: reads the rest of a move into dst one pixel at a time, from o, and returns the
 * new o. */
static uint32_t fifo_read_pixels(uint8_t *dst, uint32_t n, uint32_t o) {
    while (o < n && g_x.py < g_x.rrh) {
        o = fifo_store_pixel(dst, n, o);
    }
    return o;
}

/** Reads the local to host move into dst in the order the pixels were asked for, and returns the
 *  bytes it read. */
uint32_t gs_read_fifo(uint8_t *dst, uint32_t n) {
    dfs::gs::drain(); // the raster thread has finished every draw the read depends on
    if (!g_x.active || g_x.dir != kDirLocalToHost) {
        std::memset(dst, 0, n);
        return 0;
    }
    const uint32_t unit = fifo_unit(g_x.psm);
    uint32_t o = unit ? fifo_read_rows(dst, n, unit) : 0;
    if (o < n && g_x.py < g_x.rrh) {
        o = fifo_read_pixels(dst, n, o);
    }
    if (o < n) {
        std::memset(dst + o, 0, n - o);
    }
    if (g_x.py >= g_x.rrh) {
        g_x.active = false;
    }
    return o;
}

// ---- register writes ----
namespace {
constexpr uint32_t kCsrSignalBit = 1;
constexpr uint32_t kCsrFinishBit = 2;
constexpr uint32_t kCsrVsyncBit = 8;
constexpr uint64_t kImrSignalMask = 0x100;
constexpr uint64_t kImrFinishMask = 0x200;
constexpr uint64_t kImrVsyncMask = 0x800;
constexpr int kHalfRegisterBits = 32;
constexpr uint64_t kLowHalfMask = 0xFFFFFFFFull;
constexpr uint64_t kHighHalfMask = ~kLowHalfMask;
} // namespace

/** Raster thread: applies a write of SIGNAL, which sets the ID bits its mask selects. */
static void write_signal_id(uint64_t v) {
    // the mask is the high half of this write
    const uint64_t old = g_siglblid.load(std::memory_order_relaxed);
    const uint32_t id = static_cast<uint32_t>(v);
    const uint32_t msk = static_cast<uint32_t>(v >> kHalfRegisterBits);
    g_siglblid.store((old & ~static_cast<uint64_t>(msk) & kLowHalfMask) | (id & msk) |
                         (old & kHighHalfMask),
                     std::memory_order_relaxed);
}

/** Raster thread: applies a write of LABEL, which sets the high half ID bits its mask selects. */
static void write_label_id(uint64_t v) {
    const uint64_t old = g_siglblid.load(std::memory_order_relaxed);
    const uint32_t id = static_cast<uint32_t>(v);
    const uint32_t msk = static_cast<uint32_t>(v >> kHalfRegisterBits);
    const uint64_t high = ((old >> kHalfRegisterBits) & ~static_cast<uint64_t>(msk)) | (id & msk);
    g_siglblid.store((old & kLowHalfMask) | (high << kHalfRegisterBits), std::memory_order_relaxed);
}

/** Raster thread: runs the SIGNAL, FINISH and LABEL writes, and stores any other register. */
static void gs_reg_write_event(int r, uint64_t v) {
    gs_reg[r] = v;
    switch (r) {
    case R_SIGNAL:
        write_signal_id(v);
        ++g_signals;
        gs_csr.fetch_or(kCsrSignalBit);
        if (!(gs_imr & kImrSignalMask)) {
            dfs::gs::raise_interrupts(kCsrSignalBit);
        }
        return;
    case R_FINISH:
        ++g_finishes;
        gs_csr.fetch_or(kCsrFinishBit);
        if (!(gs_imr & kImrFinishMask)) {
            dfs::gs::raise_interrupts(kCsrFinishBit);
        }
        return;
    case R_LABEL:
        write_label_id(v);
        return;
    default:
        return;
    }
}

/** Raster thread: runs the vertex writes, which kick a draw, and passes any other register on. */
static void gs_reg_write_vertex(int r, uint64_t v) {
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
    default:
        gs_reg_write_event(r, v);
        return;
    }
}

/** Raster thread: counts and applies one write of a GS register. */
static void gs_reg_write(int r, uint64_t v) {
    if (r < 0 || r >= kGsRegCount) {
        return;
    }
    ++g_reg_writes[static_cast<size_t>(r)];
    switch (r) {
    case R_PRIM:
        gs_reg[r] = v;
        draw_prim_changed();
        return;
    case R_TRXDIR:
        gs_reg[r] = v;
        xfer_begin();
        return;
    case R_HWREG: {
        uint8_t b[sizeof v];
        std::memcpy(b, &v, sizeof v);
        xfer_data(b, static_cast<uint32_t>(sizeof b));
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
        gs_reg_write_vertex(r, v);
        return;
    }
}

// ---- the GIF stream ----
namespace {
// The fields of a GIF tag, and the sizes its register list and quadwords take.
constexpr Field kTagNloop = {0, 15};
constexpr Field kTagEop = {15, 1};
constexpr Field kTagPre = {46, 1};
constexpr Field kTagPrim = {47, 11};
constexpr Field kTagFlg = {58, 2};
constexpr Field kTagNreg = {60, 4};
constexpr int kGifRegBits = 4;
constexpr uint32_t kGifQwordBytes = 16;
constexpr uint32_t kGifFlagPacked = 0;
constexpr uint32_t kGifFlagReglist = 1;
constexpr uint32_t kGifFlagImage = 2;
constexpr uint32_t kGifFlagImageAlt = 3;

/** The register descriptors of a PACKED GIF loop. */
enum PackedReg {
    kPackedPrim = 0,
    kPackedRgbaq = 1,
    kPackedSt = 2,
    kPackedUv = 3,
    kPackedXyzf2 = 4,
    kPackedXyz2 = 5,
    kPackedFog = 0xa,
    kPackedXyzf3 = 0xc,
    kPackedXyz3 = 0xd,
    kPackedAd = 0xe,
    kPackedNop = 0xf
};

// The fields of a PACKED quadword, split into its low and high doublewords.
constexpr Field kPackPrim = {0, 11};
constexpr Field kPackX = {0, 16};
constexpr Field kPackY = {32, 16};
constexpr Field kPackU = {0, 14};
constexpr Field kPackV = {32, 14};
constexpr Field kPackZf = {4, 24};
constexpr Field kPackF = {36, 8};
constexpr Field kPackZ = {0, 32};
constexpr Field kPackAdc = {47, 1};
constexpr Field kPackAddress = {0, 8};
// The fog field of an XYZF or FOG register value.
constexpr Field kRegFog = {56, 8};
// The byte offsets of the color lanes of a PACKED RGBAQ quadword.
constexpr uint32_t kRgbaqGreenOffset = 4;
constexpr uint32_t kRgbaqBlueOffset = 8;
constexpr uint32_t kRgbaqAlphaOffset = 12;

/** Moves a field value to its bit position in a register value. */
constexpr uint64_t place(Field f, uint64_t v) {
    return v << f.shift;
}
} // namespace

/** Raster thread: writes the RGBAQ of a PACKED quadword with the Q the last ST kept. */
static void gif_packed_rgbaq(const uint8_t *q) {
    const uint32_t r = q[0], g = q[kRgbaqGreenOffset], b = q[kRgbaqBlueOffset],
                   a = q[kRgbaqAlphaOffset];
    uint32_t qv;
    std::memcpy(&qv, &g_gif.q, sizeof qv);
    const uint64_t color =
        r | g << fields::kGreenShift | b << fields::kBlueShift | a << fields::kAlphaShift;
    gs_reg_write(R_RGBAQ, color | place(fields::kColorQ, qv));
}

/** Raster thread: writes the vertex of a PACKED XYZF quadword, which kicks unless ADC is set. */
static void gif_packed_xyzf(int desc, uint64_t lo, uint64_t hi) {
    const bool kick = desc == kPackedXyzf2 && !field_of(hi, kPackAdc);
    gs_reg_write(kick ? R_XYZF2 : R_XYZF3, place(fields::kVertexX, field_of(lo, kPackX)) |
                                               place(fields::kVertexY, field_of(lo, kPackY)) |
                                               place(fields::kVertexZf, field_of(hi, kPackZf)) |
                                               place(kRegFog, field_of(hi, kPackF)));
}

/** Raster thread: writes the vertex of a PACKED XYZ quadword, which kicks unless ADC is set. */
static void gif_packed_xyz(int desc, uint64_t lo, uint64_t hi) {
    const bool kick = desc == kPackedXyz2 && !field_of(hi, kPackAdc);
    gs_reg_write(kick ? R_XYZ2 : R_XYZ3, place(fields::kVertexX, field_of(lo, kPackX)) |
                                             place(fields::kVertexY, field_of(lo, kPackY)) |
                                             place(fields::kVertexZ, field_of(hi, kPackZ)));
}

/** Raster thread: writes the register that one quadword of a PACKED loop names. */
static void gif_packed(int desc, const uint8_t *q) {
    uint64_t lo, hi;
    std::memcpy(&lo, q, sizeof lo);
    std::memcpy(&hi, q + sizeof lo, sizeof hi);
    switch (desc) {
    case kPackedPrim:
        gs_reg_write(R_PRIM, field_of(lo, kPackPrim));
        break;
    case kPackedRgbaq:
        gif_packed_rgbaq(q);
        break;
    case kPackedSt:
        std::memcpy(&g_gif.q, q + sizeof lo, sizeof g_gif.q);
        gs_reg_write(R_ST, lo);
        break;
    case kPackedUv:
        gs_reg_write(R_UV, place(fields::kUvU, field_of(lo, kPackU)) |
                               place(fields::kUvV, field_of(lo, kPackV)));
        break;
    case kPackedXyzf2:
    case kPackedXyzf3:
        gif_packed_xyzf(desc, lo, hi);
        break;
    case kPackedXyz2:
    case kPackedXyz3:
        gif_packed_xyz(desc, lo, hi);
        break;
    case kPackedFog:
        gs_reg_write(R_FOG, place(kRegFog, field_of(hi, kPackF)));
        break;
    case kPackedAd:
        gs_reg_write(static_cast<int>(field_of(hi, kPackAddress)), lo);
        break;
    case kPackedNop:
        break;
    default:
        gs_reg_write(desc, lo);
        break;
    }
}

/** Raster thread: takes the next register of a loop and ends the tag after its last loop. */
static void gif_advance() {
    if (++g_gif.ri >= g_gif.nreg) {
        g_gif.ri = 0;
        if (--g_gif.left == 0) {
            g_gif.active = false;
        }
    }
}

/** Raster thread: reads a GIF tag quadword and starts its loops. */
static void gif_begin_tag(const uint8_t *p) {
    uint64_t lo, hi;
    std::memcpy(&lo, p, sizeof lo);
    std::memcpy(&hi, p + sizeof lo, sizeof hi);
    g_gif.nloop = static_cast<uint32_t>(field_of(lo, kTagNloop));
    g_gif.eop = field_of(lo, kTagEop);
    const bool pre = field_of(lo, kTagPre);
    const uint32_t prim = static_cast<uint32_t>(field_of(lo, kTagPrim));
    g_gif.flg = static_cast<uint32_t>(field_of(lo, kTagFlg));
    g_gif.nreg = static_cast<uint32_t>(field_of(lo, kTagNreg));
    if (!g_gif.nreg) {
        g_gif.nreg = kGifRegSlots;
    }
    for (int k = 0; k < kGifRegSlots; ++k) {
        g_gif.regs[k] = static_cast<uint8_t>(field_of(hi, {k * kGifRegBits, kGifRegBits}));
    }
    ++g_gif.tag_count;
    ++g_gif_tags[g_gif.flg & (kGifFlagCount - 1)];
    g_gif.ri = 0;
    g_gif.left = g_gif.nloop;
    g_gif.reglist_half = 0;
    if (pre && g_gif.flg == kGifFlagPacked) {
        gs_reg_write(R_PRIM, prim);
    }
    g_gif.active = g_gif.nloop > 0;
}

/** Raster thread: writes the two registers a REGLIST quadword carries. */
static void gif_reglist(const uint8_t *p) {
    for (int h = 0; h < 2 && g_gif.active; ++h) {
        uint64_t v;
        std::memcpy(&v, p + sizeof v * static_cast<size_t>(h), sizeof v);
        gs_reg_write(g_gif.regs[g_gif.ri], v);
        gif_advance();
    }
}

/** Raster thread: sends the image quadwords of the stream to the image move, as many as the tag has
 *  left and the stream holds, and returns how many it took. */
static uint32_t gif_image(const uint8_t *p, uint32_t available) {
    const uint32_t count = std::min(g_gif.left, available);
    xfer_data(p, count * kGifQwordBytes);
    g_gif.left -= count;
    g_gif.active = g_gif.left != 0;
    return count;
}

/** Raster thread: decodes the GIF stream and runs its register writes. */
static void raster_gif(const uint8_t *p, uint32_t nqw, int) {
    for (uint32_t i = 0; i < nqw; ++i, p += kGifQwordBytes) {
        if (!g_gif.active) {
            gif_begin_tag(p);
        } else if (g_gif.flg == kGifFlagPacked) {
            gif_packed(g_gif.regs[g_gif.ri], p);
            gif_advance();
        } else if (g_gif.flg == kGifFlagReglist) {
            gif_reglist(p);
        } else { // IMAGE (2), and 3 which the GS takes as an image too
            const uint32_t count = gif_image(p, nqw - i);
            i += count - 1;
            p += static_cast<size_t>(count - 1) * kGifQwordBytes;
        }
    }
}

/** Guest thread: queues a GIF packet stream for the raster thread to decode in order. */
void gif_write(const uint8_t *p, uint32_t nqw, int path) {
    dfs::gs::push_gif({p, static_cast<size_t>(nqw) * kGifQwordBytes}, path);
}

/** Returns the GIF status the guest reads, which shows the bus direction bit. */
uint32_t gif_stat() {
    constexpr uint32_t kGifStatDirection = 0x1000;
    return g_guest.busdir ? kGifStatDirection : 0u;
}

// ---- the privileged window ----
// The offsets of the privileged registers in their window.
static constexpr uint32_t kPrivPmode = 0x0000, kPrivSmode1 = 0x0010, kPrivSmode2 = 0x0020,
                          kPrivDispfb1 = 0x0070, kPrivDisplay1 = 0x0080, kPrivDispfb2 = 0x0090,
                          kPrivDisplay2 = 0x00a0, kPrivBgcolor = 0x00e0, kPrivCsr = 0x1000,
                          kPrivImr = 0x1010, kPrivBusdir = 0x1040, kPrivSiglblid = 0x1080;
// The event bits of the CSR, which a write of one clears, and the bit that resets the GS.
static constexpr uint64_t kCsrEventBits = 0x1F;
static constexpr uint64_t kCsrResetBit = 0x100;
// The fixed fields of the CSR the guest reads: the field flag, the FIFO state and the chip
// identity.
static constexpr Field kCsrField = {13, 1};
static constexpr Field kCsrFifoState = {14, 2};
static constexpr Field kCsrRevision = {16, 8};
static constexpr Field kCsrChipId = {24, 8};
static constexpr uint64_t kCsrFifoEmpty = 2;
static constexpr uint64_t kCsrRevisionValue = 0x1B;
static constexpr uint64_t kCsrChipIdValue = 0x55;

/** Raster thread: applies a write of the CSR, which can reset the GS and clears event bits. */
static void raster_csr(uint64_t v) {
    if (v & kCsrResetBit) {
        gs_csr.store(0);
        std::memset(gs_reg, 0, sizeof gs_reg);
        g_gif = Gif();
        g_x = Xfer();
        dfs::renderer::gs_gpu_reset();
    }
    gs_csr.fetch_and(~(v & kCsrEventBits));
}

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
        raster_csr(v);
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
    if (!gs_display_decode(shown) || !dfs::renderer::gs_gpu_present(shown, display)) {
        return;
    }
    dfs::gs::publish_frame(display, shown.width, shown.fields ? shown.height * 2 : shown.height);
}

/** Allocates local memory and starts the raster thread that owns it. */
void gs_init() {
    // Never freed at exit, since the raster thread may still write then.
    static dfs::sys::WatchedMemory *memory = nullptr;
    if (gs_vram) {
        dfs::gs::stop();
        delete memory;
    }
    memory = new dfs::sys::WatchedMemory(kGsVramWords * sizeof(uint32_t));
    gs_vram = reinterpret_cast<uint32_t *>(memory->data());
    ++gs_vram_gen;
    gs_vram_mark_all();
    dfs::renderer::gs_gpu_reset();
    dfs::gs::set_sink({raster_gif, raster_priv, raster_present});
    dfs::gs::start();
}

/** Makes each read of the event bits wait for the raster thread, or stops that. */
void gs_lockstep(bool on) {
    g_lockstep = on;
}

/** Returns the CSR value the guest reads: the event bits, the field flag and the fixed identity. */
static uint64_t csr_read() {
    if (g_lockstep && dfs::gs::running()) {
        dfs::gs::drain();
    }
    const uint64_t field = k_vblank_count() & 1;
    return (gs_csr.load() & kCsrEventBits) | place(kCsrField, field) |
           place(kCsrFifoState, kCsrFifoEmpty) | place(kCsrRevision, kCsrRevisionValue) |
           place(kCsrChipId, kCsrChipIdValue);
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
    case kPrivCsr:
        return csr_read();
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

/** Guest thread: raises the vsync event and, on a display field, hands the finished frame to the
 *  host and queues the readout of this field. */
bool gs_tick(bool display) {
    gs_csr.fetch_or(kCsrVsyncBit);
    if (!(g_guest.imr & kImrVsyncMask)) {
        k_intc_raise(0);
    }
    if (!display) {
        return false;
    }
    // The frame the raster thread finished since the last field goes to the host, then this
    // field's readout is queued behind its packets.
    ++g_field;
    bool captured_last = false;
    dfs::gs::take_frame([&captured_last](const dfs::sys::GpuDisplay &shown, int w, int h) {
        captured_last = dfs::renderer::submit(k_vblank_count(), {shown, {w, h}});
    });
    dfs::gs::push_present(g_field);
    return captured_last;
}

namespace {
/** Moves an atomic register. The raster thread is idle during a walk. */
void walk_atomic(dfs::guest::StateIo &io, std::atomic<uint64_t> &reg) {
    uint64_t value = reg.load();
    io.value(value);
    reg.store(value);
}
} // namespace

// The GPU targets, the lifted textures, the counters and the choice of the shown field stay out,
// since the guest reads none of them. Local memory itself is no table. A load leaves the picture of
// the GPU as it is until the guest draws the next field, and it marks all of local memory as
// written, so no texture or palette from before the load is used again.
void walk_gs(dfs::guest::StateIo &io) {
    using dfs::guest::fields;
    if (dfs::gs::running()) {
        dfs::gs::drain();
    }
    fields(io, gs_reg, gs_imr, gs_pmode, gs_smode1, gs_smode2, gs_dispfb, gs_display, gs_bgcolor,
           gs_extbuf);
    walk_atomic(io, gs_csr);
    walk_atomic(io, g_siglblid);
    fields(io, g_guest.pmode, g_guest.smode1, g_guest.smode2, g_guest.dispfb, g_guest.display,
           g_guest.bgcolor, g_guest.imr, g_guest.busdir);
    dfs::guest::walk_map(io, g_guest.other,
                         [](dfs::guest::StateIo &at, uint64_t &v) { at.value(v); });
    fields(io, g_gif.active, g_gif.nloop, g_gif.left, g_gif.nreg, g_gif.flg, g_gif.ri, g_gif.eop,
           g_gif.regs, g_gif.reglist_half, g_gif.reglist_pending, g_gif.q);
    fields(io, g_x.active, g_x.dir, g_x.psm, g_x.bw, g_x.bp, g_x.sx, g_x.sy, g_x.dx, g_x.dy,
           g_x.rrw, g_x.rrh, g_x.px, g_x.py, g_x.bytes_left, g_x.carry, g_x.ncarry,
           g_x.nibble_pending, g_x.have_nibble);
    walk_gs_draw(io);
}

/** Writes the privileged write counts and the register write counts of the report. */
static void stats_registers(FILE *f) {
    dfs_write_text(f, "gs: privileged writes:");
    for (auto &kv : g_guest.writes) {
        dfs_write_text(f, " %04x x%llu", kv.first, (unsigned long long)kv.second);
    }
    dfs_write_text(f, "\ngs: register writes:");
    for (unsigned r = 0; r < g_reg_writes.size(); ++r) {
        if (g_reg_writes[r]) {
            dfs_write_text(f, " %02x x%llu", r, (unsigned long long)g_reg_writes[r]);
        }
    }
    dfs_write_text(f, "\n");
}

/** Writes the report of the GS counters, the display registers and the register write counts. */
void gs_stats(FILE *f) {
    // A failure report can run before the raster thread ever started, so it has nothing to wait on.
    if (dfs::gs::running()) {
        dfs::gs::drain();
    }
    dfs::gs::write_stats(f);
    dfs_write_text(f, "gs raster: image moves %llu bytes in %llu ms\n",
                   (unsigned long long)g_xfer_bytes,
                   (unsigned long long)(g_xfer_ns / kNanosPerMilli));
    draw_report(f);
    dfs_write_text(f,
                   "gs: tags packed %llu reglist %llu image %llu, vertices %llu, prims drawn %llu, "
                   "in %llu out %llu, signals %llu finishes %llu\n",
                   (unsigned long long)g_gif_tags[kGifFlagPacked],
                   (unsigned long long)g_gif_tags[kGifFlagReglist],
                   (unsigned long long)g_gif_tags[kGifFlagImage] +
                       (unsigned long long)g_gif_tags[kGifFlagImageAlt],
                   (unsigned long long)gs_vertices, (unsigned long long)gs_prims_drawn,
                   (unsigned long long)g_transfers_in, (unsigned long long)g_transfers_out,
                   (unsigned long long)g_signals, (unsigned long long)g_finishes);
    dfs_write_text(f,
                   "gs: pmode %016llx smode2 %016llx dispfb1 %016llx display1 %016llx dispfb2 "
                   "%016llx display2 %016llx bgcolor %016llx\n",
                   (unsigned long long)gs_pmode, (unsigned long long)gs_smode2,
                   (unsigned long long)gs_dispfb[0], (unsigned long long)gs_display[0],
                   (unsigned long long)gs_dispfb[1], (unsigned long long)gs_display[1],
                   (unsigned long long)gs_bgcolor);
    stats_registers(f);
}
