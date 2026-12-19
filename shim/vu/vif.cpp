// SPDX-License-Identifier: GPL-3.0-or-later
// VIF1: the decoder of the word stream that DMA channel 1 and the FIFO feed. UNPACK into VU1 data
// memory with the cycle, mask, row, column and mode rules, MPG into VU1 micro memory, DIRECT into
// the GIF, MSCAL, MSCNT and MSCALF into the VU1 interpreter, the offset and base registers of the
// double buffer.
#include "shim.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

namespace {
std::vector<uint8_t> g_buf;
size_t g_pos = 0;
uint32_t g_cl = 1, g_wl = 1, g_mode = 0, g_mask = 0, g_base = 0, g_ofst = 0, g_tops = 0, g_itop = 0,
         g_itops = 0, g_mark = 0, g_dbf = 0, g_top = 0;
uint32_t g_row[4], g_col[4];
uint32_t g_fdr = 0, g_tpc = 0;
std::map<uint32_t, uint64_t> g_cmd_count;
uint64_t g_mscal = 0, g_unpacks = 0, g_mpg_bytes = 0, g_directs = 0, g_dropped = 0;
} // namespace

uint32_t vif1_top() {
    return g_top;
}
void vif1_set_tpc(uint32_t t) {
    g_tpc = t;
}
uint32_t vif1_itop() {
    return g_itop;
}

uint64_t vif1_reg_read(uint32_t off) {
    switch (off) {
    case 0x00:
        return g_fdr ? (1u << 23) : 0;
    case 0x30:
        return g_mark;
    case 0x100:
        return g_cl | g_wl << 8;
    case 0x110:
        return g_mode;
    case 0x1C0:
        return g_tops;
    case 0x1D0:
        return g_itops;
    }
    return 0;
}
void vif1_reg_write(uint32_t off, uint64_t v) {
    switch (off) {
    case 0x00:
        g_fdr = (v >> 23) & 1;
        break;
    case 0x10:
        if (v & 1) {
            g_buf.clear();
            g_pos = 0;
        }
        break;
    case 0x30:
        g_mark = (uint32_t)v;
        break;
    }
}

static uint32_t rdw(size_t at) {
    uint32_t v;
    std::memcpy(&v, &g_buf[at], 4);
    return v;
}

// The data size in bytes of an UNPACK and the number of source groups.
static uint32_t unpack_bytes(uint32_t cmd, uint32_t num) {
    uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3;
    uint32_t groups = num;
    if (g_cl < g_wl)
        groups = (num / g_wl) * g_cl + ((num % g_wl) < g_cl ? (num % g_wl) : g_cl);
    uint32_t comps = vn + 1, bits = vl == 0 ? 32 : vl == 1 ? 16 : vl == 2 ? 8 : 16;
    uint32_t total = vl == 3 ? groups * 16 : groups * comps * bits;
    return ((total + 31) / 32) * 4;
}

static void do_unpack(uint32_t cmd, uint32_t imm, uint32_t num, const uint8_t *src) {
    uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3;
    bool masked = (cmd >> 4) & 1;
    bool usn = (imm >> 14) & 1, flg = (imm >> 15) & 1;
    uint32_t addr = (imm & 0x3FF) + (flg ? g_tops : 0);
    uint8_t *dm = vu1_get()->data;
    uint32_t comps = vn + 1;
    uint32_t sp = 0; // bit position in the source
    auto get = [&](uint32_t bits) -> uint32_t {
        uint32_t v = 0;
        uint32_t at = sp >> 3;
        if (bits == 32)
            std::memcpy(&v, src + at, 4);
        else if (bits == 16) {
            uint16_t h;
            std::memcpy(&h, src + at, 2);
            v = h;
        } else
            v = src[at];
        sp += bits;
        return v;
    };
    uint32_t cl = g_cl, wl = g_wl ? g_wl : 1;
    uint32_t cycle_pos = 0;
    for (uint32_t i = 0; i < num; ++i) {
        uint32_t ofs, j;
        bool fill = false;
        if (cl >= wl) {
            ofs = (i / wl) * cl + (i % wl);
            j = i % wl;
        } else {
            ofs = i;
            j = i % wl;
            fill = j >= cl;
        }
        (void)cycle_pos;
        uint32_t d[4] = {0, 0, 0, 0};
        if (!fill) {
            if (vl == 3) {
                uint32_t v = get(16);
                d[0] = (v & 31) << 3;
                d[1] = ((v >> 5) & 31) << 3;
                d[2] = ((v >> 10) & 31) << 3;
                d[3] = (v >> 15) << 7;
            } else {
                uint32_t bits = vl == 0 ? 32 : vl == 1 ? 16 : 8;
                for (uint32_t k = 0; k < comps; ++k) {
                    uint32_t v = get(bits);
                    if (!usn) {
                        if (bits == 16)
                            v = (uint32_t)(int32_t)(int16_t)v;
                        else if (bits == 8)
                            v = (uint32_t)(int32_t)(int8_t)v;
                    }
                    d[k] = v;
                }
                if (vn == 0)
                    d[1] = d[2] = d[3] = d[0];
            }
        }
        uint32_t *dst = (uint32_t *)(dm + (((addr + ofs) & 0x3FF) * 16));
        uint32_t jj = j < 3 ? j : 3;
        for (uint32_t k = 0; k < 4; ++k) {
            uint32_t m = masked ? (g_mask >> (jj * 8 + k * 2)) & 3 : 0;
            uint32_t v;
            if (m == 3)
                continue;
            if (m == 1)
                v = g_row[k];
            else if (m == 2)
                v = g_col[jj];
            else {
                v = d[k];
                if (g_mode == 1)
                    v += g_row[k];
                else if (g_mode == 2) {
                    v += g_row[k];
                    g_row[k] = v;
                }
            }
            dst[k] = v;
        }
    }
    ++g_unpacks;
}

static void run_vu(uint32_t pc) {
    g_top = g_tops;
    g_itop = g_itops;
    g_dbf ^= 1;
    g_tops = g_base + (g_dbf ? g_ofst : 0);
    ++g_mscal;
    vu1_run(pc);
}

void vif1_write(const uint8_t *p, uint32_t nbytes) {
    g_buf.insert(g_buf.end(), p, p + nbytes);
    for (;;) {
        size_t avail = g_buf.size() - g_pos;
        if (avail < 4)
            break;
        uint32_t code = rdw(g_pos);
        uint32_t cmd = (code >> 24) & 0x7F, num = (code >> 16) & 0xFF, imm = code & 0xFFFF;
        ++g_cmd_count[cmd];
        size_t used = 4;
        if (cmd >= 0x60) {
            uint32_t n = num ? num : 256;
            uint32_t sz = unpack_bytes(cmd, n);
            if (avail < 4 + sz)
                break;
            do_unpack(cmd, imm, n, &g_buf[g_pos + 4]);
            used = 4 + sz;
        } else
            switch (cmd) {
            case 0x00:
                break;
            case 0x01:
                g_cl = imm & 0xFF;
                g_wl = (imm >> 8) & 0xFF;
                break;
            case 0x02:
                g_ofst = imm & 0x3FF;
                g_dbf = 0;
                g_tops = g_base;
                break;
            case 0x03:
                g_base = imm & 0x3FF;
                break;
            case 0x04:
                g_itops = imm & 0x3FF;
                break;
            case 0x05:
                g_mode = imm & 3;
                break;
            case 0x06:
                break;
            case 0x07:
                g_mark = imm;
                break;
            case 0x10:
            case 0x11:
            case 0x13:
                break;
            case 0x14:
            case 0x15:
                run_vu(imm);
                break;
            case 0x17:
                run_vu(g_tpc);
                break;
            case 0x20:
                if (avail < 8)
                    goto more;
                g_mask = rdw(g_pos + 4);
                used = 8;
                break;
            case 0x30:
                if (avail < 20)
                    goto more;
                for (int i = 0; i < 4; ++i)
                    g_row[i] = rdw(g_pos + 4 + 4 * i);
                used = 20;
                break;
            case 0x31:
                if (avail < 20)
                    goto more;
                for (int i = 0; i < 4; ++i)
                    g_col[i] = rdw(g_pos + 4 + 4 * i);
                used = 20;
                break;
            case 0x4A: {
                uint32_t n = num ? num : 256;
                if (avail < 4 + n * 8)
                    goto more;
                uint32_t at = (imm & 0x7FF) * 8;
                auto *micro = vu1_get()->micro;
                for (uint32_t i = 0; i < n * 8; ++i)
                    micro[(at + i) & 0x3FFF] = g_buf[g_pos + 4 + i];
                g_mpg_bytes += n * 8;
                vu1_micro_touched();
                used = 4 + n * 8;
                break;
            }
            case 0x50:
            case 0x51: {
                uint32_t n = imm ? imm : 65536;
                if (avail < 4 + (size_t)n * 16)
                    goto more;
                gif_write(&g_buf[g_pos + 4], n, 2);
                ++g_directs;
                used = 4 + (size_t)n * 16;
                break;
            }
            default:
                std::fprintf(stderr, "vif1: code 0x%08x not served\n", code);
                ++g_dropped;
                break;
            }
        g_pos += used;
        continue;
    more:
        --g_cmd_count[cmd];
        break;
    }
    if (g_pos > 65536 || g_pos == g_buf.size()) {
        g_buf.erase(g_buf.begin(), g_buf.begin() + g_pos);
        g_pos = 0;
    }
}

void vif_stats(FILE *f) {
    std::fprintf(
        f, "vif1: mscal %llu unpacks %llu mpg bytes %llu directs %llu dropped %llu, codes:",
        (unsigned long long)g_mscal, (unsigned long long)g_unpacks, (unsigned long long)g_mpg_bytes,
        (unsigned long long)g_directs, (unsigned long long)g_dropped);
    for (auto &kv : g_cmd_count)
        std::fprintf(f, " %02x x%llu", kv.first, (unsigned long long)kv.second);
    std::fprintf(f, "\n");
}
