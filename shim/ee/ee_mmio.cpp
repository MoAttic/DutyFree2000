// SPDX-License-Identifier: GPL-3.0-or-later
// The DMA channels, the timers and the register windows of the EE shim.
#include "ee/ee_state.h"
#include "gs/gs_state.h"
#include "iop/sound.h"
#include "ps2_stubs.h"
#include "shim.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include "sys/sys_time.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace ee_state;

// ---- the DMA ----

/** Returns the host pointer of a DMA address, in the scratchpad when the flag bit is set. */
static uint8_t *dma_ptr(uint32_t a) {
    if (a & kSprFlag) {
        return g_spr + (a & kSprQuadMask);
    }
    return ram_ptr(a);
}

/** Hands the bytes of one DMA packet to the device behind the channel. */
static void dma_push(int ch, const uint8_t *p, uint32_t nbytes) {
    if (ch == kDmaVif1) {
        vif1_write(p, nbytes);
    } else if (ch == kDmaGif) {
        gif_write(p, nbytes / kQuadBytes, kGifPath3);
    } else if (ch == kDmaVif0) { /* VIF0: nothing listens */
    } else {
        shim_missing("dma channel " + std::to_string(ch) + " to a device not served");
    }
}

/** Marks a channel finished and raises its interrupt when the status mask asks for it. */
static void dma_done(int ch) {
    g_ch[ch].chcr &= ~kChcrStart;
    g_dstat |= 1u << ch;
    if (g_dstat & (1u << (kDstatMaskShift + (unsigned)ch))) {
        k_dmac_raise(ch);
    }
}

/** Moves a channel to memory from the GS FIFO. */
static void dma_from_device(int ch) {
    Chan &c = g_ch[ch];
    if (ch != kDmaVif1) {
        shim_missing("dma channel to memory on channel " + std::to_string(ch));
    }
    uint32_t nb = c.qwc * kQuadBytes;
    uint32_t got = gs_read_fifo(dma_ptr(c.madr), nb);
    (void)got;
    c.madr += nb;
    c.qwc = 0;
    dma_done(ch);
}

/** One decoded source chain tag. */
struct DmaTag {
    uint32_t qwc;
    uint32_t id;
    uint32_t addr;
    bool irq;
};

/** The two address stack entries of call and return tags. */
struct AsrStack {
    int depth = 0;
    uint32_t asr[kAsrDepth] = {0, 0};
};

/** Where a chain tag sends the transfer: the data, the next tag and whether it ends. */
struct ChainStep {
    uint32_t data = 0;
    uint32_t next = 0;
    bool end = false;
};

/** Decodes the tag found at a chain address. */
static DmaTag dma_read_tag(uint32_t tadr, uint64_t *lo) {
    std::memcpy(lo, dma_ptr(tadr), kHalfQuadBytes);
    DmaTag tag;
    tag.qwc = (uint32_t)(*lo & kHalfWordMask);
    tag.id = (uint32_t)((*lo >> kTagIdShift) & kTagIdMask);
    tag.addr = (uint32_t)(*lo >> kTagAddrShift);
    tag.irq = ((*lo >> kTagIrqShift) & 1) != 0;
    return tag;
}

/** Works out the data and next tag addresses of a call or return tag. */
static ChainStep dma_step_stack(const DmaTag &tag, uint32_t tadr, AsrStack &stack) {
    ChainStep s;
    s.data = tadr + kQuadBytes;
    if (tag.id == kTagCall) {
        if (stack.depth < kAsrDepth) {
            stack.asr[stack.depth++] = tadr + kQuadBytes + tag.qwc * kQuadBytes;
        }
        s.next = tag.addr;
    } else if (stack.depth > 0) {
        s.next = stack.asr[--stack.depth];
    } else {
        s.end = true;
    }
    return s;
}

/** Works out the data and next tag addresses that a tag id selects. */
static ChainStep dma_step(const DmaTag &tag, uint32_t tadr, AsrStack &stack) {
    ChainStep s;
    switch (tag.id) {
    case kTagRefe:
        s.data = tag.addr;
        s.end = true;
        break;
    case kTagCnt:
        s.data = tadr + kQuadBytes;
        s.next = tadr + kQuadBytes + tag.qwc * kQuadBytes;
        break;
    case kTagNext:
        s.data = tadr + kQuadBytes;
        s.next = tag.addr;
        break;
    case kTagRef:
    case kTagRefs:
        s.data = tag.addr;
        s.next = tadr + kQuadBytes;
        break;
    case kTagCall:
    case kTagRet:
        s = dma_step_stack(tag, tadr, stack);
        break;
    default:
        s.data = tadr + kQuadBytes;
        s.end = true;
        break;
    }
    return s;
}

/** Walks the source chain of a channel until an end tag or an interrupt tag. */
static void dma_chain(int ch) {
    Chan &c = g_ch[ch];
    uint32_t tadr = c.tadr;
    AsrStack stack;
    for (int guard = 0; guard < kMaxChainTags; ++guard) {
        uint64_t lo;
        DmaTag tag = dma_read_tag(tadr, &lo);
        c.chcr = (c.chcr & kHalfWordMask) | ((uint32_t)(lo >> kHalfWordShift) << kHalfWordShift);
        if (c.chcr & kChcrTte) {
            dma_push(ch, dma_ptr(tadr) + kHalfQuadBytes, kHalfQuadBytes); // the upper tag half
        }
        ChainStep s = dma_step(tag, tadr, stack);
        if (tag.qwc) {
            dma_push(ch, dma_ptr(s.data), tag.qwc * kQuadBytes);
        }
        c.madr = s.data + tag.qwc * kQuadBytes;
        c.tadr = s.end ? tadr + kQuadBytes : s.next;
        c.qwc = 0;
        tadr = s.next;
        const bool interrupted = tag.irq && (c.chcr & kChcrTie);
        if (s.end || interrupted) {
            break;
        }
    }
    dma_done(ch);
}

/** Starts a transfer of the VIF0, VIF1 or GIF channel. */
static void dma_start_device(int ch) {
    Chan &c = g_ch[ch];
    bool to_mem = !(c.chcr & 1);
    uint32_t mod = (c.chcr >> kChcrModeShift) & kChcrModeMask;
    if (to_mem) {
        dma_from_device(ch);
    } else if (mod == kModeNormal) {
        dma_push(ch, dma_ptr(c.madr), c.qwc * kQuadBytes);
        c.madr += c.qwc * kQuadBytes;
        c.qwc = 0;
        dma_done(ch);
    } else if (mod == kModeChain) {
        dma_chain(ch);
    } else {
        shim_missing("dma interleave mode");
    }
}

/** Starts a copy between main memory and the scratchpad. */
static void dma_start_spr(int ch) {
    Chan &c = g_ch[ch];
    uint32_t nb = c.qwc * kQuadBytes;
    if (((c.chcr >> kChcrModeShift) & kChcrModeMask) != kModeNormal) {
        shim_missing("spr dma in chain mode on channel " + std::to_string(ch));
    }
    if (ch == kDmaToSpr) {
        std::memcpy(g_spr + (c.sadr & kSprQuadMask), dma_ptr(c.madr), nb);
    } else {
        std::memcpy(dma_ptr(c.madr), g_spr + (c.sadr & kSprQuadMask), nb);
    }
    c.madr += nb;
    c.sadr += nb;
    c.qwc = 0;
    dma_done(ch);
}

/** Starts the transfer of a channel the CHCR write just armed. */
static void dma_start(int ch) {
    if (ch == kDmaVif1 || ch == kDmaGif || ch == kDmaVif0) {
        dma_start_device(ch);
        return;
    }
    if (ch == kDmaToSpr || ch == kDmaFromSpr) { // to and from the scratchpad
        dma_start_spr(ch);
        return;
    }
    // IPU, SIF and the rest: the transfer is taken as done
    static int logged = 0;
    if (logged++ < kMaxUnservedDmaLogs) {
        dfs_write_text(stderr, "dma: channel %d started, taken as done (not served)\n", ch);
    }
    g_ch[ch].qwc = 0;
    dma_done(ch);
}

// ---- the windows ----

/** Reads a timer counter as the ticks of its clock since it was started. */
static uint64_t timer_count(int i) {
    Timer &t = g_timers[i];
    uint32_t clk = t.mode & kTimerClockMask;
    uint64_t ns = k_now_ns() - t.start;
    uint64_t ticks = (ns / dfs::sys::kNsPerSecond) * kBusClockHz +
                     (ns % dfs::sys::kNsPerSecond) * kBusClockHz / dfs::sys::kNsPerSecond;
    if (clk == kTimerClock16) {
        ticks >>= kClockShift16;
    } else if (clk == kTimerClock256) {
        ticks >>= kClockShift256;
    } else if (clk == kTimerClockHblank) {
        ticks = ns / kHblankNs;
    }
    return ticks & kTimerCountMask;
}

namespace {
/** Reads a register of the timer window. */
uint64_t read_timer_reg(uint32_t p) {
    int i = (int)((p >> kTimerIndexShift) & kTimerIndexMask);
    switch (p & kTimerRegMask) {
    case kRegFirst:
        return timer_count(i);
    case kRegSecond:
        return g_timers[i].mode;
    case kRegThird:
        return g_timers[i].comp;
    default:
        return 0;
    }
}

/** Reads a register of the GIF window. */
uint64_t read_gif_reg(uint32_t p) {
    if (p == kGifStatAddr) {
        return gif_stat();
    }
    if (p == kGifCtrlAddr) {
        return g_gif_ctrl;
    }
    if (p == kGifModeAddr) {
        return g_gif_mode;
    }
    return 0;
}

/** Finds the channel and the register offset that an address of the DMA window names. */
bool dma_locate(uint32_t p, int &idx, uint32_t &offset) {
    size_t b = kDmaBankCount;
    while (b > 1 && p < kDmaBanks[b - 1].base) {
        --b;
    }
    const DmaBank &bank = kDmaBanks[b - 1];
    idx = bank.first + (int)((p - bank.base) >> bank.shift);
    uint32_t base = bank.base + ((uint32_t)(idx - bank.first) << bank.shift);
    offset = p - base;
    return idx >= 0 && idx < kChannelCount;
}

/** Reads a register of one DMA channel. */
uint64_t read_dma_channel(uint32_t p) {
    int idx;
    uint32_t offset;
    if (!dma_locate(p, idx, offset)) {
        return 0;
    }
    const Chan &ch = g_ch[idx];
    switch (offset) {
    case kRegFirst:
        return ch.chcr;
    case kRegSecond:
        return ch.madr;
    case kRegThird:
        return ch.qwc;
    case kRegFourth:
        return ch.tadr;
    case kRegFifth:
        return ch.asr0;
    case kRegSixth:
        return ch.asr1;
    case kRegSadr:
        return ch.sadr;
    default:
        return 0;
    }
}

/** Finds the word that a global DMA register address names, or null for other addresses. */
uint32_t *dma_global_reg(uint32_t p) {
    switch (p) {
    case kDctrlAddr:
        return &g_dctrl;
    case kDstatAddr:
        return &g_dstat;
    case kDpcrAddr:
        return &g_dpcr;
    case kDsqwcAddr:
        return &g_dsqwc;
    case kDrbsrAddr:
        return &g_drbsr;
    case kDrborAddr:
        return &g_drbor;
    case kDstadrAddr:
        return &g_dstadr;
    case kDenablewAddr:
        return &g_denablew;
    default:
        return nullptr;
    }
}

/** Reads a global DMA or INTC register, telling through found whether the address is one. */
uint64_t read_global_reg(uint32_t p, bool &found) {
    found = true;
    if (p == kIntcStatAddr) {
        return k_intc_stat();
    }
    if (p == kIntcMaskAddr) {
        return k_intc_mask();
    }
    if (p == kDenablewAltAddr) {
        return g_denablew;
    }
    const uint32_t *reg = dma_global_reg(p);
    if (reg) {
        return *reg;
    }
    found = false;
    return 0;
}

/** Copies a window of VU memory out for a read of the given width. */
uint64_t read_vu_memory(const uint8_t *base, uint32_t offset, int width) {
    uint64_t v = 0;
    std::memcpy(&v, base + offset, (size_t)access_bytes(width));
    return v;
}

/** Reads a register of the VU or GS windows, or the plain value a register keeps. */
uint64_t read_far_reg(uint32_t p, int width) {
    if (in_range(p, kVuBase, kVu0End)) {
        return 0; // VU0 micro and data memory
    }
    if (in_range(p, kVu1MicroBase, kVu1DataBase)) {
        return read_vu_memory(vu1_get()->micro, p - kVu1MicroBase, width);
    }
    if (in_range(p, kVu1DataBase, kVuEnd)) {
        return read_vu_memory(vu1_get()->data, p - kVu1DataBase, width);
    }
    if (in_range(p, kGsPrivBase, kGsPrivEnd)) {
        return gs_priv_read(p - kGsPrivBase);
    }
    auto it = g_regs.find(p);
    return it == g_regs.end() ? 0 : it->second;
}
} // namespace

/** Reads a memory mapped register window of the EE. */
uint64_t mmio_read(uint32_t a, int width, R5900Context *c) {
    note(a, width, false, c ? c->pc : 0);
    if (is_spr(a)) {
        uint64_t v = 0;
        std::memcpy(&v, g_spr + (a & kSprMask), (size_t)access_bytes(width));
        return v;
    }
    uint32_t p = phys(a);
    if (in_range(p, kTimerBase, kTimerEnd)) {
        return read_timer_reg(p);
    }
    if (in_range(p, kGifBase, kGifEnd)) {
        return read_gif_reg(p);
    }
    if (in_range(p, kVif0Base, kVifEnd)) {
        return 0; // VIF0 and VIF1 registers read as zero
    }
    if (in_range(p, kDmaBase, kDmaEnd)) {
        return read_dma_channel(p);
    }
    bool found;
    uint64_t v = read_global_reg(p, found);
    return found ? v : read_far_reg(p, width);
}

namespace {
/** Collects a line of the EE serial port and prints it when the line ends. */
void write_serial(uint64_t v) {
    static std::string line;
    char ch = (char)(v & kByteMask);
    if (ch == '\n') {
        dfs_write_text(stderr, "serial: %s\n", line.c_str());
        line.clear();
    } else if (ch != '\r') {
        line += ch;
    }
}

/** Writes a register of the timer window. */
void write_timer_reg(uint32_t p, uint64_t v) {
    Timer &t = g_timers[(p >> kTimerIndexShift) & kTimerIndexMask];
    switch (p & kTimerRegMask) {
    case kRegFirst:
        t.start = k_now_ns();
        break;
    case kRegSecond:
        t.mode = ((uint32_t)v & ~kTimerFlagBits) | (t.mode & kTimerFlagBits & ~(uint32_t)v);
        break;
    case kRegThird:
        t.comp = (uint32_t)v;
        break;
    default:
        break;
    }
}

/** Writes a register of one DMA channel and starts the transfer when the start bit is set. */
void write_dma_channel(uint32_t p, uint64_t v) {
    int idx;
    uint32_t offset;
    if (!dma_locate(p, idx, offset)) {
        return;
    }
    Chan &ch = g_ch[idx];
    uint32_t w = (uint32_t)v;
    switch (offset) {
    case kRegFirst:
        ch.chcr = w;
        if (ch.chcr & kChcrStart) {
            dma_start(idx);
        }
        break;
    case kRegSecond:
        ch.madr = w;
        break;
    case kRegThird:
        ch.qwc = w & kHalfWordMask;
        break;
    case kRegFourth:
        ch.tadr = w;
        break;
    case kRegFifth:
        ch.asr0 = w;
        break;
    case kRegSixth:
        ch.asr1 = w;
        break;
    case kRegSadr:
        ch.sadr = w;
        break;
    default:
        break;
    }
}

/** Writes a global DMA or INTC register, telling whether the address is one. */
bool write_global_reg(uint32_t p, uint64_t v) {
    uint32_t w = (uint32_t)v;
    if (p == kDstatAddr) { // the low half is cleared by a one, the high half toggles by a one
        g_dstat &= ~(w & kHalfWordMask);
        g_dstat ^= (w & kUpperHalfMask);
        return true;
    }
    if (p == kIntcStatAddr) {
        k_intc_stat_write(w);
        return true;
    }
    if (p == kIntcMaskAddr) {
        k_intc_mask_write(w);
        return true;
    }
    uint32_t *reg = dma_global_reg(p);
    if (reg) {
        *reg = w;
    }
    return reg != nullptr;
}

/** Writes a narrow store into the GIF FIFO, which fills a quad word and goes on when full. */
void write_gif_fifo(uint64_t v, int width) {
    auto &[q, have] = g_gif_fifo;
    int w = access_bytes(width);
    std::memcpy(q + have, &v, (size_t)w);
    have += (uint32_t)w;
    if (have >= kQuadBytes) {
        gif_write(q, 1, kGifPath3);
        have = 0;
    }
}

/** Writes a register of the GIF, VIF or FIFO windows, telling whether the address is one. */
bool write_pipe_reg(uint32_t p, uint64_t v, int width) {
    if (in_range(p, kGifBase, kGifEnd)) {
        if (p == kGifCtrlAddr) {
            g_gif_ctrl = (uint32_t)v;
        } else if (p == kGifModeAddr) {
            g_gif_mode = (uint32_t)v;
        }
    } else if (in_range(p, kVif0Base, kVif1Base)) {
        return true;
    } else if (in_range(p, kVif1Base, kVifEnd)) {
        vif1_reg_write(p - kVif1Base, v);
    } else if (in_range(p, kVifFifoBase, kGifFifoBase)) {
        uint8_t b[kHalfQuadBytes];
        std::memcpy(b, &v, kHalfQuadBytes);
        vif1_write(b, (uint32_t)access_bytes(width));
    } else if (in_range(p, kGifFifoBase, kFifoEnd)) {
        write_gif_fifo(v, width);
    } else {
        return false;
    }
    return true;
}

/** Writes a register of the VU or GS windows, or keeps the value of a plain register. */
void write_far_reg(uint32_t p, uint64_t v, int width) {
    size_t bytes = (size_t)access_bytes(width);
    if (in_range(p, kVu1MicroBase, kVu1DataBase)) {
        std::memcpy(vu1_get()->micro + (p - kVu1MicroBase), &v, bytes);
        vu1_micro_touched();
    } else if (in_range(p, kVu1DataBase, kVuEnd)) {
        std::memcpy(vu1_get()->data + (p - kVu1DataBase), &v, bytes);
    } else if (in_range(p, kVuBase, kVu0End)) {
        return; // VU0
    } else if (in_range(p, kGsPrivBase, kGsPrivEnd)) {
        gs_priv_write(p - kGsPrivBase, v);
    } else {
        g_regs[p] = v;
    }
}
} // namespace

/** Writes a memory mapped register window of the EE. */
void mmio_write(uint32_t a, int width, uint64_t v, R5900Context *c) {
    note(a, width, true, c ? c->pc : 0);
    if (is_spr(a)) {
        std::memcpy(g_spr + (a & kSprMask), &v, (size_t)access_bytes(width));
        return;
    }
    uint32_t p = phys(a);
    if (p == kSerialAddr) { // the serial port of the EE: the program's kernel printf
        write_serial(v);
    } else if (in_range(p, kTimerBase, kTimerEnd)) {
        write_timer_reg(p, v);
    } else if (in_range(p, kDmaBase, kDmaEnd)) {
        write_dma_channel(p, v);
    } else if (!write_pipe_reg(p, v, width) && !write_global_reg(p, v)) {
        write_far_reg(p, v, width);
    }
}

/** Writes a whole quad word to a register window. */
void mmio_write128(uint32_t a, const uint8_t *q) {
    note(a, kQuadBytes, true, 0);
    uint32_t p = phys(a);
    if (in_range(p, kVifFifoBase, kGifFifoBase)) {
        vif1_write(q, kQuadBytes);
    } else if (in_range(p, kGifFifoBase, kFifoEnd)) {
        gif_write(q, 1, kGifPath3);
    } else if (is_spr(a)) {
        std::memcpy(g_spr + (a & kSprQuadMask), q, kQuadBytes);
    } else if (in_range(p, kVu1MicroBase, kVu1DataBase)) {
        std::memcpy(vu1_get()->micro + (p - kVu1MicroBase), q, kQuadBytes);
        vu1_micro_touched();
    } else if (in_range(p, kVu1DataBase, kVuEnd)) {
        std::memcpy(vu1_get()->data + (p - kVu1DataBase), q, kQuadBytes);
    } else {
        uint64_t v[2];
        std::memcpy(v, q, kQuadBytes);
        mmio_write(a, kMaxAccessBytes, v[0], nullptr);
    }
}
