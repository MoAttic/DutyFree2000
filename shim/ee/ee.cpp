// SPDX-License-Identifier: GPL-3.0-or-later
// The shim, the EE machine. Main memory, the call table, the trap table of group one, the SIF
// overrides of group two and the register windows of group three (RECOMP.md): timers, DMA, INTC,
// GIF, VIF1, VU memory, GS. Headless. Every call or window the shim does not serve stops the run
// with exit 78 and the line "boot-missing: ...".
#include "client/snd_public.h"
#include "gs/gs_state.h"
#include "iop/sound.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "qcommon/com_public.h"
#include "shim.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

extern PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[];

PS2Runtime *g_rt;
uint8_t *g_ram;

namespace {
std::map<int, std::string> g_sysnames; // number to name, from the census of the program
struct Win {
    uint64_t n = 0;
    uint32_t first_pc = 0;
};
std::map<std::pair<uint32_t, int>, Win> g_win; // (address, width*2+write) to count
uint64_t g_checkpoints = 0;
uint32_t g_lastpc = 0;
uint64_t g_limit = 50000000;
uint32_t g_heap_end = 0x02000000;
std::map<uint32_t, std::string> g_func_names;
std::map<uint32_t, uint64_t>
    g_regs; // a window register the shim has no meaning for keeps what was written
alignas(16) uint8_t g_spr[PS2Runtime::scratchpadSize];
struct Timer {
    uint64_t start = 0;
    uint32_t mode = 0, comp = 0;
};
Timer g_timers[4];
struct Chan {
    uint32_t chcr = 0, madr = 0, qwc = 0, tadr = 0, asr0 = 0, asr1 = 0, sadr = 0;
};
Chan g_ch[10];
uint32_t g_dctrl = 0, g_dstat = 0, g_dpcr = 0, g_dsqwc = 0, g_drbsr = 0, g_drbor = 0, g_dstadr = 0,
         g_denablew = 0x1201;
uint32_t g_gif_ctrl = 0, g_gif_mode = 0;
std::vector<uint32_t> g_rpc_ids;
FILE *g_calltrace = nullptr;
uint64_t g_calltrace_n = 0;
} // namespace

uint8_t *PS2Runtime::scratchpad() {
    return g_spr;
}

void shim_syscall(int n, const std::string &name) {
    g_sysnames[n] = name;
}

void shim_load_names(const char *path) {
    FILE *f = std::fopen(path, "r");
    if (!f)
        return;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        int n;
        char name[128];
        if (std::sscanf(line, "%d\t%127s", &n, name) == 2)
            g_sysnames[n] = name;
    }
    std::fclose(f);
}

void shim_dump_trace(const char *path) {
    FILE *f = std::fopen(path, "w");
    if (!f)
        return;
    std::fprintf(f, "address\twidth\taccess\tcount\tfirst_pc\n");
    for (auto &kv : g_win)
        std::fprintf(f, "0x%08x\t%d\t%s\t%llu\t0x%08x\n", kv.first.first, kv.first.second >> 1,
                     (kv.first.second & 1) ? "w" : "r", (unsigned long long)kv.second.n,
                     kv.second.first_pc);
    std::fclose(f);
}

void shim_set_limit(unsigned long long n) {
    g_limit = n;
}
void shim_set_calltrace(const char *p, unsigned long long n) {
    g_calltrace = std::fopen(p, "w");
    g_calltrace_n = n;
}

static std::map<std::string, uint64_t> g_trapcount;
static uint32_t g_ring[64];
static uint32_t g_ringi;
void shim_report(FILE *f) {
    if (g_rt && g_rt->interpretedPC)
        std::fprintf(f, "interpreter: branch 0x%08x, %llu promoted calls\n", g_rt->interpretedPC,
                     (unsigned long long)g_rt->nativeCalls);
    sound_log_state("report");
    std::fprintf(f, "recent calls:");
    for (int i = 0; i < 64; ++i)
        std::fprintf(f, " %x", g_ring[(g_ringi + i) & 63]);
    std::fprintf(f, "\n");
    std::fprintf(f, "traps:");
    for (auto &kv : g_trapcount)
        std::fprintf(f, " %s x%llu", kv.first.c_str(), (unsigned long long)kv.second);
    std::fprintf(f, "\n");
    gs_stats(f);
    vif_stats(f);
    vu1_report(f);
}

static void note(uint32_t a, int width, bool w, uint32_t pc) {
    uint32_t pp = a & 0x1FFFFFFFu;
    if ((pp >= 0x11000000 && pp < 0x12000000) || (a >> 28) == 7 ||
        (pp >= 0x10004000 && pp < 0x10008000))
        return; // memories and FIFOs, not registers
    if (g_win.size() > 100000)
        return;
    Win &x = g_win[{a, width * 2 + (w ? 1 : 0)}];
    if (!x.n++)
        x.first_pc = pc;
}

[[noreturn]] void shim_missing(const std::string &what) {
    std::fprintf(stderr, "boot-missing: %s (pc 0x%08x, %llu guest calls, %llu traps)\n",
                 what.c_str(), g_lastpc, g_rt ? (unsigned long long)g_rt->guestCalls : 0ull,
                 g_rt ? (unsigned long long)g_rt->syscalls : 0ull);
    shim_dump_trace("trace-mmio.tsv");
    shim_report(stderr);
    std::exit(78);
}
[[noreturn]] static void missing(R5900Context *ctx, const std::string &what) {
    g_lastpc = ctx ? ctx->pc : 0;
    shim_missing(what);
}

// ---- the DMA ----
static uint8_t *dma_ptr(uint32_t a) {
    if (a & 0x80000000u)
        return g_spr + (a & 0x3FF0u);
    return ram_ptr(a);
}
static void dma_push(int ch, const uint8_t *p, uint32_t nbytes) {
    if (ch == 1)
        vif1_write(p, nbytes);
    else if (ch == 2)
        gif_write(p, nbytes / 16, 3);
    else if (ch == 0) { /* VIF0: nothing listens */
    } else
        shim_missing("dma channel " + std::to_string(ch) + " to a device not served");
}
static void dma_done(int ch) {
    g_ch[ch].chcr &= ~0x100u;
    g_dstat |= 1u << ch;
    if (g_dstat & (1u << (16 + ch)))
        k_dmac_raise(ch);
}
static void dma_start(int ch) {
    Chan &c = g_ch[ch];
    bool to_mem = !(c.chcr & 1);
    uint32_t mod = (c.chcr >> 2) & 3;
    if (ch == 1 || ch == 2 || ch == 0) {
        if (to_mem) {
            if (ch != 1)
                shim_missing("dma channel to memory on channel " + std::to_string(ch));
            uint32_t nb = c.qwc * 16;
            uint32_t got = gs_read_fifo(dma_ptr(c.madr), nb);
            (void)got;
            c.madr += nb;
            c.qwc = 0;
            dma_done(ch);
            return;
        }
        if (mod == 0) {
            dma_push(ch, dma_ptr(c.madr), c.qwc * 16);
            c.madr += c.qwc * 16;
            c.qwc = 0;
            dma_done(ch);
            return;
        }
        if (mod == 1) {
            uint32_t tadr = c.tadr;
            int asp = 0;
            uint32_t asr[2] = {0, 0};
            for (int guard = 0; guard < 1000000; ++guard) {
                uint64_t lo, hi;
                std::memcpy(&lo, dma_ptr(tadr), 8);
                std::memcpy(&hi, dma_ptr(tadr) + 8, 8);
                uint32_t qwc = (uint32_t)(lo & 0xFFFF), id = (uint32_t)((lo >> 28) & 7),
                         addr = (uint32_t)(lo >> 32);
                bool irq = (lo >> 31) & 1;
                c.chcr = (c.chcr & 0xFFFF) | ((uint32_t)(lo >> 16) << 16);
                if (c.chcr & 0x40)
                    dma_push(ch, dma_ptr(tadr) + 8, 8); // TTE: the upper half of the tag
                uint32_t data = 0, next = 0;
                bool end = false;
                switch (id) {
                case 0:
                    data = addr;
                    end = true;
                    break;
                case 1:
                    data = tadr + 16;
                    next = tadr + 16 + qwc * 16;
                    break;
                case 2:
                    data = tadr + 16;
                    next = addr;
                    break;
                case 3:
                case 4:
                    data = addr;
                    next = tadr + 16;
                    break;
                case 5:
                    data = tadr + 16;
                    if (asp < 2)
                        asr[asp++] = tadr + 16 + qwc * 16;
                    next = addr;
                    break;
                case 6:
                    data = tadr + 16;
                    if (asp > 0)
                        next = asr[--asp];
                    else
                        end = true;
                    break;
                default:
                    data = tadr + 16;
                    end = true;
                    break;
                }
                if (qwc)
                    dma_push(ch, dma_ptr(data), qwc * 16);
                c.madr = data + qwc * 16;
                c.tadr = end ? tadr + 16 : next;
                c.qwc = 0;
                tadr = next;
                if (end)
                    break;
                if (irq && (c.chcr & 0x80))
                    break;
            }
            dma_done(ch);
            return;
        }
        shim_missing("dma interleave mode");
    }
    if (ch == 9 || ch == 8) { // to and from the scratchpad
        uint32_t nb = c.qwc * 16;
        if (mod == 0) {
            if (ch == 9)
                std::memcpy(g_spr + (c.sadr & 0x3FF0), dma_ptr(c.madr), nb);
            else
                std::memcpy(dma_ptr(c.madr), g_spr + (c.sadr & 0x3FF0), nb);
            c.madr += nb;
            c.sadr += nb;
            c.qwc = 0;
            dma_done(ch);
            return;
        }
        shim_missing("spr dma in chain mode on channel " + std::to_string(ch));
    }
    // IPU, SIF and the rest: the transfer is taken as done
    static int logged = 0;
    if (logged++ < 20)
        std::fprintf(stderr, "dma: channel %d started, taken as done (not served)\n", ch);
    c.qwc = 0;
    dma_done(ch);
}

// ---- the windows ----
static uint64_t timer_count(int i) {
    Timer &t = g_timers[i];
    uint32_t clk = t.mode & 3;
    uint64_t ns = k_now_ns() - t.start;
    uint64_t busclk = 147456000ull;
    uint64_t ticks = (ns / 1000000000ull) * busclk + (ns % 1000000000ull) * busclk / 1000000000ull;
    if (clk == 1)
        ticks >>= 4;
    else if (clk == 2)
        ticks >>= 8;
    else if (clk == 3)
        ticks = ns / 63552;
    return ticks & 0xFFFF;
}

uint64_t mmio_read(uint32_t a, int width, R5900Context *c) {
    uint32_t pc = c ? c->pc : 0;
    note(a, width, false, pc);
    if ((a >> 28) == 7) {
        uint64_t v = 0;
        std::memcpy(&v, g_spr + (a & 0x3FFF), width > 8 ? 8 : width);
        return v;
    }
    uint32_t p = a & 0x1FFFFFFFu;
    if (p >= 0x10000000 && p < 0x10002000) {
        int i = (p >> 11) & 3;
        switch (p & 0x7FF) {
        case 0x00:
            return timer_count(i);
        case 0x10:
            return g_timers[i].mode;
        case 0x20:
            return g_timers[i].comp;
        default:
            return 0;
        }
    }
    if (p >= 0x10003000 && p < 0x10003100) { // GIF
        if (p == 0x10003020)
            return gif_stat();
        if (p == 0x10003000)
            return g_gif_ctrl;
        if (p == 0x10003010)
            return g_gif_mode;
        return 0;
    }
    if (p >= 0x10003800 && p < 0x10004000)
        return 0; // VIF0
    if (p >= 0x10003C00 && p < 0x10004000)
        return vif1_reg_read(p - 0x10003C00);
    if (p >= 0x10008000 && p < 0x1000E000) {
        int idx = -1;
        uint32_t base = 0;
        if (p < 0x1000B000) {
            idx = (p - 0x10008000) >> 12;
            base = 0x10008000 + idx * 0x1000;
        } else if (p < 0x1000C000) {
            idx = 3 + ((p - 0x1000B000) >> 10);
            base = 0x1000B000 + (idx - 3) * 0x400;
        } else if (p < 0x1000D000) {
            idx = 5 + ((p - 0x1000C000) >> 10);
            base = 0x1000C000 + (idx - 5) * 0x400;
        } else {
            idx = 8 + ((p - 0x1000D000) >> 10);
            base = 0x1000D000 + (idx - 8) * 0x400;
        }
        if (idx >= 0 && idx < 10) {
            Chan &ch = g_ch[idx];
            switch (p - base) {
            case 0x00:
                return ch.chcr;
            case 0x10:
                return ch.madr;
            case 0x20:
                return ch.qwc;
            case 0x30:
                return ch.tadr;
            case 0x40:
                return ch.asr0;
            case 0x50:
                return ch.asr1;
            case 0x80:
                return ch.sadr;
            }
        }
        return 0;
    }
    switch (p) {
    case 0x1000E000:
        return g_dctrl;
    case 0x1000E010:
        return g_dstat;
    case 0x1000E020:
        return g_dpcr;
    case 0x1000E030:
        return g_dsqwc;
    case 0x1000E040:
        return g_drbsr;
    case 0x1000E050:
        return g_drbor;
    case 0x1000E060:
        return g_dstadr;
    case 0x1000F000:
        return k_intc_stat();
    case 0x1000F010:
        return k_intc_mask();
    case 0x1000F520:
        return g_denablew;
    case 0x1000F590:
        return g_denablew;
    }
    if (p >= 0x11000000 && p < 0x11004000)
        return 0; // VU0 micro memory
    if (p >= 0x11004000 && p < 0x11008000)
        return 0; // VU0 data memory
    if (p >= 0x11008000 && p < 0x1100C000) {
        uint64_t v = 0;
        std::memcpy(&v, vu1_get()->micro + (p - 0x11008000), width > 8 ? 8 : width);
        return v;
    }
    if (p >= 0x1100C000 && p < 0x11010000) {
        uint64_t v = 0;
        std::memcpy(&v, vu1_get()->data + (p - 0x1100C000), width > 8 ? 8 : width);
        return v;
    }
    if (p >= 0x12000000 && p < 0x12002000)
        return gs_priv_read(p - 0x12000000);
    auto it = g_regs.find(p);
    return it == g_regs.end() ? 0 : it->second;
}

void mmio_write(uint32_t a, int width, uint64_t v, R5900Context *c) {
    uint32_t pc = c ? c->pc : 0;
    note(a, width, true, pc);
    if ((a >> 28) == 7) {
        std::memcpy(g_spr + (a & 0x3FFF), &v, width > 8 ? 8 : width);
        return;
    }
    uint32_t p = a & 0x1FFFFFFFu;
    if (p == 0x1000f180) { // the serial port of the EE: the program's kernel printf. A line goes to
                           // stderr.
        static std::string line;
        if ((v & 0xFF) == '\n') {
            std::fprintf(stderr, "serial: %s\n", line.c_str());
            line.clear();
        } else if ((v & 0xFF) != '\r')
            line += (char)(v & 0xFF);
        return;
    }
    if (p >= 0x10000000 && p < 0x10002000) {
        int i = (p >> 11) & 3;
        switch (p & 0x7FF) {
        case 0x00:
            g_timers[i].start = k_now_ns();
            break;
        case 0x10:
            g_timers[i].mode = ((uint32_t)v & ~0xC00u) | (g_timers[i].mode & 0xC00u & ~(uint32_t)v);
            break;
        case 0x20:
            g_timers[i].comp = (uint32_t)v;
            break;
        }
        return;
    }
    if (p >= 0x10003000 && p < 0x10003100) {
        if (p == 0x10003000) {
            g_gif_ctrl = (uint32_t)v;
            return;
        }
        if (p == 0x10003010) {
            g_gif_mode = (uint32_t)v;
            return;
        }
        return;
    }
    if (p >= 0x10003800 && p < 0x10003C00)
        return;
    if (p >= 0x10003C00 && p < 0x10004000) {
        vif1_reg_write(p - 0x10003C00, v);
        return;
    }
    if (p >= 0x10005000 && p < 0x10006000) {
        uint8_t b[8];
        std::memcpy(b, &v, 8);
        vif1_write(b, width > 8 ? 8 : width);
        return;
    }
    if (p >= 0x10006000 &&
        p < 0x10007000) { // a narrow store fills a quad word, which goes on when full
        static uint8_t q[16];
        static int have = 0;
        int w = width > 8 ? 8 : width;
        std::memcpy(q + have, &v, w);
        have += w;
        if (have >= 16) {
            gif_write(q, 1, 3);
            have = 0;
        }
        return;
    }
    if (p >= 0x10008000 && p < 0x1000E000) {
        int idx = -1;
        uint32_t base = 0;
        if (p < 0x1000B000) {
            idx = (p - 0x10008000) >> 12;
            base = 0x10008000 + idx * 0x1000;
        } else if (p < 0x1000C000) {
            idx = 3 + ((p - 0x1000B000) >> 10);
            base = 0x1000B000 + (idx - 3) * 0x400;
        } else if (p < 0x1000D000) {
            idx = 5 + ((p - 0x1000C000) >> 10);
            base = 0x1000C000 + (idx - 5) * 0x400;
        } else {
            idx = 8 + ((p - 0x1000D000) >> 10);
            base = 0x1000D000 + (idx - 8) * 0x400;
        }
        if (idx >= 0 && idx < 10) {
            Chan &ch = g_ch[idx];
            switch (p - base) {
            case 0x00:
                ch.chcr = (uint32_t)v;
                if ((ch.chcr & 0x100) && (g_dctrl & 1 || true))
                    dma_start(idx);
                break;
            case 0x10:
                ch.madr = (uint32_t)v;
                break;
            case 0x20:
                ch.qwc = (uint32_t)v & 0xFFFF;
                break;
            case 0x30:
                ch.tadr = (uint32_t)v;
                break;
            case 0x40:
                ch.asr0 = (uint32_t)v;
                break;
            case 0x50:
                ch.asr1 = (uint32_t)v;
                break;
            case 0x80:
                ch.sadr = (uint32_t)v;
                break;
            }
        }
        return;
    }
    switch (p) {
    case 0x1000E000:
        g_dctrl = (uint32_t)v;
        return;
    case 0x1000E010: { // the low half is cleared by a one, the high half toggles by a one
        uint32_t w = (uint32_t)v;
        g_dstat &= ~(w & 0xFFFF);
        g_dstat ^= (w & 0xFFFF0000u);
        return;
    }
    case 0x1000E020:
        g_dpcr = (uint32_t)v;
        return;
    case 0x1000E030:
        g_dsqwc = (uint32_t)v;
        return;
    case 0x1000E040:
        g_drbsr = (uint32_t)v;
        return;
    case 0x1000E050:
        g_drbor = (uint32_t)v;
        return;
    case 0x1000E060:
        g_dstadr = (uint32_t)v;
        return;
    case 0x1000F000:
        k_intc_stat_write((uint32_t)v);
        return;
    case 0x1000F010:
        k_intc_mask_write((uint32_t)v);
        return;
    case 0x1000F590:
        g_denablew = (uint32_t)v;
        return;
    }
    if (p >= 0x11008000 && p < 0x1100C000) {
        std::memcpy(vu1_get()->micro + (p - 0x11008000), &v, width > 8 ? 8 : width);
        vu1_micro_touched();
        return;
    }
    if (p >= 0x1100C000 && p < 0x11010000) {
        std::memcpy(vu1_get()->data + (p - 0x1100C000), &v, width > 8 ? 8 : width);
        return;
    }
    if (p >= 0x11000000 && p < 0x11008000)
        return; // VU0
    if (p >= 0x12000000 && p < 0x12002000) {
        gs_priv_write(p - 0x12000000, v);
        return;
    }
    g_regs[p] = v;
}

void mmio_write128(uint32_t a, const uint8_t *q) {
    note(a, 16, true, 0);
    uint32_t p = a & 0x1FFFFFFFu;
    if (p >= 0x10005000 && p < 0x10006000) {
        vif1_write(q, 16);
        return;
    }
    if (p >= 0x10006000 && p < 0x10007000) {
        gif_write(q, 1, 3);
        return;
    }
    if ((a >> 28) == 7) {
        std::memcpy(g_spr + (a & 0x3FF0), q, 16);
        return;
    }
    if (p >= 0x11008000 && p < 0x1100C000) {
        std::memcpy(vu1_get()->micro + (p - 0x11008000), q, 16);
        vu1_micro_touched();
        return;
    }
    if (p >= 0x1100C000 && p < 0x11010000) {
        std::memcpy(vu1_get()->data + (p - 0x1100C000), q, 16);
        return;
    }
    uint64_t v[2];
    std::memcpy(v, q, 16);
    mmio_write(a, 8, v[0], nullptr);
}

uint8_t PS2Runtime::Load8(uint8_t *, R5900Context *c, uint32_t a) {
    return (uint8_t)host.mmio_read(a, 1, c);
}
uint16_t PS2Runtime::Load16(uint8_t *, R5900Context *c, uint32_t a) {
    return (uint16_t)host.mmio_read(a, 2, c);
}
uint32_t PS2Runtime::Load32(uint8_t *, R5900Context *c, uint32_t a) {
    return (uint32_t)host.mmio_read(a, 4, c);
}
uint64_t PS2Runtime::Load64(uint8_t *, R5900Context *c, uint32_t a) {
    return host.mmio_read(a, 8, c);
}
__m128i PS2Runtime::Load128(uint8_t *, R5900Context *c, uint32_t a) {
    uint64_t v[2] = {host.mmio_read(a, 8, c), 0};
    if ((a >> 28) == 7)
        std::memcpy(&v[1], g_spr + ((a & 0x3FFF) | 8), 8);
    return _mm_set_epi64x((long long)v[1], (long long)v[0]);
}
void PS2Runtime::Store8(uint8_t *, R5900Context *c, uint32_t a, uint8_t v) {
    host.mmio_write(a, 1, v, c);
}
void PS2Runtime::Store16(uint8_t *, R5900Context *c, uint32_t a, uint16_t v) {
    host.mmio_write(a, 2, v, c);
}
void PS2Runtime::Store32(uint8_t *, R5900Context *c, uint32_t a, uint32_t v) {
    host.mmio_write(a, 4, v, c);
}
void PS2Runtime::Store64(uint8_t *, R5900Context *c, uint32_t a, uint64_t v) {
    host.mmio_write(a, 8, v, c);
}
void PS2Runtime::Store128(uint8_t *, R5900Context *c, uint32_t a, __m128i v) {
    alignas(16) uint8_t b[16];
    _mm_store_si128((__m128i *)b, v);
    g_lastpc = c ? c->pc : 0;
    host.mmio_write128(a, b);
}

uint64_t shim_work_ns() {
    return dfs::work_ns(g_checkpoints, g_rt ? g_rt->guestCalls : 0, vu1_get()->instructions);
}

bool PS2Runtime::eeCheckpointDue() {
    if (++g_checkpoints > g_limit) {
        std::fprintf(stderr,
                     "boot-limit: %llu checkpoints, %llu guest calls, %llu traps, last pc 0x%08x, "
                     "%llu vsyncs\n",
                     (unsigned long long)g_checkpoints, (unsigned long long)guestCalls,
                     (unsigned long long)syscalls, g_lastpc, (unsigned long long)k_vblank_count());
        shim_dump_trace("trace-mmio.tsv");
        shim_report(stderr);
        std::exit(0);
    }
    k_checkpoint();
    return false;
}

bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, uint32_t target, uint32_t,
                                     uint32_t, GuestBranchKind kind, const char *) {
    if (kind == GuestBranchKind::Return)
        return true;
    uint32_t t = target & 0x1FFFFFFFu;
    if (t < g_ps2RecompiledFunctionTableBase || t >= g_ps2RecompiledFunctionTableEnd || (t & 3))
        missing(ctx, "call target outside the program 0x" + std::to_string(t));
    auto native = game_promote_lookup(t);
    auto fn =
        native ? native : g_ps2RecompiledFunctionTable[(t - g_ps2RecompiledFunctionTableBase) >> 2];
    if (!fn) {
        char b[64];
        std::snprintf(b, sizeof b, "no function at 0x%08x", t);
        missing(ctx, b);
    }
    if (native)
        ++nativeCalls;
    ++guestCalls;
    g_lastpc = target;
    g_ring[g_ringi++ & 63] = target;
    static uint64_t from = std::getenv("TS_CALLTRACE_FROM")
                               ? std::strtoull(std::getenv("TS_CALLTRACE_FROM"), nullptr, 10)
                               : 0;
    if (g_calltrace && g_calltrace_n && k_vblank_count() >= from) {
        std::fprintf(g_calltrace, "%llu %08x\n", (unsigned long long)k_vblank_count(), target);
        if (--g_calltrace_n == 0) {
            std::fflush(g_calltrace);
        }
    }
    // A self recursive call is made by the generator as a goto inside the function, with $ra set to
    // a label after the call. The function returns when the innermost frame does a jr $ra, with pc
    // at that label. The function has a switch on pc at its start that resumes at the label. So the
    // runtime calls it again while pc stays inside the same function.
    const uint32_t entry_ra = (uint32_t)_mm_cvtsi128_si32(ctx->r[31]);
    fn(ram, ctx, this);
    // The table lists the resume labels of a function as entries that point at the function itself.
    while (!native && ctx->pc != entry_ra && ctx->pc >= g_ps2RecompiledFunctionTableBase &&
           ctx->pc < g_ps2RecompiledFunctionTableEnd && !(ctx->pc & 3) &&
           g_ps2RecompiledFunctionTable[(ctx->pc - g_ps2RecompiledFunctionTableBase) >> 2] == fn) {
        {
            static int nr = 0;
            if (nr++ < 1)
                std::fprintf(stderr,
                             "run: a self recursive call of function 0x%08x resumed at 0x%08x\n", t,
                             ctx->pc);
        }
        fn(ram, ctx, this);
    }
    return kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall;
}

void PS2Runtime::handleBreak(uint8_t *, R5900Context *c) {
    missing(c, "break instruction");
}
void PS2Runtime::SignalException(R5900Context *c, PS2Exception e) {
    missing(c, "exception " + std::to_string((int)e));
}
void PS2Runtime::executeVU0Microprogram(uint8_t *, R5900Context *c, uint32_t a) {
    char b[64];
    std::snprintf(b, sizeof b, "vu0 microprogram 0x%x", a);
    missing(c, b);
}

static uint32_t gpr(R5900Context *c, int r) {
    return (uint32_t)_mm_cvtsi128_si32(c->r[r]);
}
static void setv0(R5900Context *c, uint32_t v) {
    c->r[2] = _mm_cvtsi64_si128((int64_t)(int32_t)v);
}

// Group one. The number is in v1. A negative number is the interrupt form of the call.
void PS2Runtime::handleSyscall(uint8_t *, R5900Context *c, uint32_t) {
    ++syscalls;
    g_rt = this;
    host.kernel_trap(static_cast<int>(gpr(c, 3)), c);
}

static void kernel_trap(int n, R5900Context *c) {
    auto it = g_sysnames.find(n);
    std::string name = it == g_sysnames.end() ? "?" : it->second;
    ++g_trapcount[name];
    if (k_syscall(name, c))
        return;
    if (name == "SetGsCrt") {
        uint32_t omode = gpr(c, 5);
        uint64_t ns = (omode == 3) ? 20000000ull : 16683333ull;
        k_set_vblank_ns(ns);
        audio_set_vblank_ns(ns);
        setv0(c, 0);
        return;
    }
    if (name == "FlushCache" || name == "iFlushCache" || name == "SetVSyncFlag" ||
        name == "ResetEE" || name == "InitAlarm" || name == "CpuConfig" || name == "iCpuConfig" ||
        name == "EnableCache" || name == "DisableCache" || name == "sceSifStopDma" ||
        name == "SetOsdConfigParam" || name == "sceSifSetDChain" || name == "sceSifSetDma" ||
        name == "ForceRead" || name == "ForceWrite") {
        setv0(c, 0);
        return;
    }
    if (name == "Deci2Call") { // the tty of the program: its text goes to stderr
        static uint32_t handler = 0, opt = 0;
        uint32_t fn = gpr(c, 4), ap = gpr(c, 5) & 0x1FFFFFFF;
        auto arg = [&](int i) {
            uint32_t v;
            std::memcpy(&v, g_ram + ap + 4 * i, 4);
            return v;
        };
        if (fn == 1) {
            opt = arg(1);
            handler = arg(2);
            setv0(c, 1);
            return;
        }
        if (fn == 3 && handler) {
            k_call_guest(handler, 3, 0, opt);
            k_call_guest(handler, 4, 0, opt);
            setv0(c, 0);
            return;
        }
        if (fn == 6) {
            uint32_t len = arg(2);
            const char *t = (const char *)(g_ram + (arg(1) & 0x1FFFFFFF));
            if (len > 12) {
                std::fprintf(stderr, "tty: ");
                std::fwrite(t + 12, 1, len - 12, stderr);
                if (t[len - 1] != '\n')
                    std::fputc('\n', stderr);
            }
            setv0(c, len);
            return;
        }
        if (fn == 0x10) {
            std::fprintf(stderr, "tty: %s\n", (const char *)(g_ram + (arg(0) & 0x1FFFFFFF)));
            setv0(c, 0);
            return;
        }
        setv0(c, 0);
        return;
    }
    // The console's setup: English, 4:3. Bit fields: screen type bit 1, version bit 13 (2 means the
    // language is valid), language bit 16.
    if (name == "GetOsdConfigParam") {
        uint32_t v = (2u << 13) | (1u << 16);
        std::memcpy(g_ram + (gpr(c, 4) & 0x1FFFFFFF), &v, 4);
        setv0(c, 0);
        return;
    }
    if (name == "GsPutIMR" || name == "iGsPutIMR") {
        gs_imr = gpr(c, 4);
        setv0(c, 0);
        return;
    }
    if (name == "sceSifDmaStat") {
        setv0(c, (uint32_t)-1);
        return;
    }
    if (name == "GsGetIMR" || name == "iGsGetIMR") {
        setv0(c, (uint32_t)gs_imr);
        return;
    }
    if (name == "EndOfHeap") {
        setv0(c, g_heap_end);
        return;
    }
    // RFU060 is the kernel's SetupThread: a0 gp, a1 stack, a2 stack size. It returns the stack
    // pointer of the main thread.
    if (name == "RFU060" || name == "SetupThread") {
        uint32_t st = gpr(c, 5);
        setv0(c, (st == 0xFFFFFFFFu || st == 0) ? 0x01FFFFF0u : st + gpr(c, 6) - 0x10);
        return;
    }
    // RFU061 is the kernel's heap set up: a0 heap start, a1 size or -1. It returns the end of the
    // heap.
    if (name == "RFU061") {
        uint32_t sz = gpr(c, 5);
        g_heap_end = (sz == 0xFFFFFFFFu) ? 0x01E00000u : gpr(c, 4) + sz;
        setv0(c, g_heap_end);
        return;
    }
    if (name == "Exit") {
        std::fprintf(stderr, "boot: the program called %s\n", name.c_str());
        shim_dump_trace("trace-mmio.tsv");
        shim_report(stderr);
        std::exit(0);
    }
    char b[96];
    std::snprintf(b, sizeof b, "syscall %d %s", n, name.c_str());
    missing(c, b);
}

// Group two. The calls that set up answer at once. A call of an IOP server goes to the server of
// the shim.
namespace ps2_stubs {
// clang-format off
#define OK(name) void name(uint8_t *, R5900Context *c, PS2Runtime *) { setv0(c, 0); }
OK(sceSifWriteBackDCache) OK(sceSifInitRpc) OK(sceSifInitIopHeap) OK(sceSifInitCmd)
OK(sceSifAddCmdHandler) OK(sceSifCheckStatRpc)
#undef OK
    // clang-format on
    void sceSifSetDma(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    uint32_t tbl = gpr(c, 4) & 0x1FFFFFFFu, n = gpr(c, 5);
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t src = 0, dst = 0, sz = 0;
        if (tbl + i * 16 + 12 > PS2_RAM_SIZE)
            break;
        std::memcpy(&src, ram + tbl + i * 16, 4);
        std::memcpy(&dst, ram + tbl + i * 16 + 4, 4);
        std::memcpy(&sz, ram + tbl + i * 16 + 8, 4);
        uint32_t s = src & 0x1FFFFFFFu;
        if (sz && s + sz <= PS2_RAM_SIZE)
            sound_iop_write(dst, ram + s, sz);
    }
    setv0(c, 1);
}
void sceSifSyncIop(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 1);
}
void sceSifRebootIop(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 1);
}
// The client struct of the SIF RPC: header of 16 bytes, then command, buf, cbuf, end_function,
// end_param, server.
void sceSifBindRpc(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    uint32_t client = gpr(c, 4) & 0x1FFFFFFF, id = gpr(c, 5);
    size_t idx = 0;
    while (idx < g_rpc_ids.size() && g_rpc_ids[idx] != id)
        ++idx;
    if (idx == g_rpc_ids.size())
        g_rpc_ids.push_back(id);
    uint32_t server = 0x7000 + (uint32_t)idx;
    std::memcpy(ram + client + 36, &server, 4);
    std::fprintf(stderr, "rpc: bind id 0x%08x\n", id);
    setv0(c, 0);
}
void sceSifAllocIopHeap(uint8_t *, R5900Context *c, PS2Runtime *) {
    static uint32_t top = 0x00200000;
    uint32_t at = top;
    top += (gpr(c, 4) + 63) & ~63u;
    setv0(c, at);
}
} // namespace ps2_stubs
namespace ps2_syscalls {
void sceSifSendCmd(uint8_t *, R5900Context *c, PS2Runtime *) {
    missing(c, "sif send cmd");
}
void sceSifLoadModule(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    static uint32_t id =
        1; // the IOP module is not run. Its server is a part of the shim (RECOMP.md, group two).
    std::fprintf(stderr, "iop: load module %s\n", (const char *)(ram + (gpr(c, 4) & 0x1FFFFFFF)));
    setv0(c, id++);
}
// a0 client, a1 function, a2 mode, a3 send, t0 send size, t1 receive, t2 receive size, t3 end
// function, stack 0 its argument.
void sceSifCallRpc(uint8_t *ram, R5900Context *c, PS2Runtime *rt) {
    uint32_t client = gpr(c, 4) & 0x1FFFFFFF, server;
    std::memcpy(&server, ram + client + 36, 4);
    uint32_t id =
        (server >= 0x7000 && server - 0x7000 < g_rpc_ids.size()) ? g_rpc_ids[server - 0x7000] : 0;
    uint32_t endarg;
    std::memcpy(&endarg, ram + (gpr(c, 29) & 0x1FFFFFFF), 4);
    setv0(c, 0);
    if (std::getenv("TS_RPCLOG"))
        std::fprintf(
            stderr,
            "rpc: call id 0x%08x fn %u mode %u send 0x%x/%u recv 0x%x/%u end 0x%x arg 0x%x\n", id,
            gpr(c, 5), gpr(c, 6), gpr(c, 7), gpr(c, 8), gpr(c, 9), gpr(c, 10), gpr(c, 11), endarg);
    if (!rt->host.sif_call(id, gpr(c, 5), gpr(c, 7), gpr(c, 8), gpr(c, 9), gpr(c, 10), gpr(c, 11),
                           endarg))
        missing(c, "unserved SIF call");
    setv0(c, 0);
}
} // namespace ps2_syscalls

game_import_t shim_imports() {
    return {kernel_trap, iop_rpc, mmio_read, mmio_write, mmio_write128};
}

std::optional<game_export_t> GetGameAPI(game_import_t imports) {
    if (!imports.kernel_trap || !imports.sif_call || !imports.mmio_read || !imports.mmio_write ||
        !imports.mmio_write128)
        return std::nullopt;
    if (std::strcmp(game_version(), "unknown") != 0 &&
        !game_register_native_promotions(game_version()))
        return std::nullopt;
    return game_export_t(imports);
}

int game_export_t::boot(uint8_t *rdram, uint32_t entry) const {
    if (!rdram)
        return 1;
    R5900Context ctx;
    ctx.pc = entry;
    uint32_t t = entry & 0x1FFFFFFFu;
    if (t < g_ps2RecompiledFunctionTableBase || t >= g_ps2RecompiledFunctionTableEnd || (t & 3)) {
        std::fprintf(stderr, "boot-missing: entry 0x%08x outside function table [0x%08x, 0x%08x)\n",
                     entry, g_ps2RecompiledFunctionTableBase, g_ps2RecompiledFunctionTableEnd);
        return 1;
    }
    auto fn = game_promote_lookup(t);
    if (!fn)
        fn = g_ps2RecompiledFunctionTable[(t - g_ps2RecompiledFunctionTableBase) >> 2];
    if (!fn) {
        std::fprintf(stderr, "boot-missing: no function at entry 0x%08x\n", entry);
        return 1;
    }
    PS2Runtime rt(host);
    rt.rdram = rdram;
    g_rt = &rt;
    g_ram = rdram;
    struct Unbind {
        ~Unbind() {
            g_rt = nullptr;
            g_ram = nullptr;
        }
    } unbind;
    fn(rdram, &ctx, &rt);
    return rt.exitCode;
}
