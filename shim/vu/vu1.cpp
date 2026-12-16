// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 interpreter, stage B. It runs any program the game sends by MPG, as the reference of RECOMP.md. Each
// instruction word is an upper and a lower half. The upper half runs first on the live registers. The lower half
// reads the registers as they stood before the pair. Floats follow the VU: no infinity or NaN (an overflow gives
// the largest finite value), a denormal is zero, and the MAC, status and clip flags are kept.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <map>
#include <vector>
#include <set>
#include "vu/vu1.h"
#include "vu/vu1_compiled.h"

struct VU1PairContext {
    VU1 *v;
    uint32_t snap_vf[32][4];
    uint32_t snap_mac, snap_status, snap_clip;
    bool branch, absolute;
    uint32_t target;
    uint32_t upper_word, lower_word;
};

static VU1 g_vu;
VU1 *vu1_get() { return &g_vu; }

#ifndef VU1_NO_SHIM
#include "shim.h"
static std::map<std::pair<uint64_t, uint32_t>, uint64_t> g_programs;   // (hash of micro memory, entry) to count
static uint64_t g_micro_hash = 0;
static std::vector<uint8_t> g_kick_log;
static bool g_kick_logging = false;
static bool g_micro_dirty = true;
void vu1_micro_touched() { g_micro_dirty = true; }
void vu1_run(uint32_t pc) {
    VU1 *v = &g_vu;
    if (g_micro_dirty) {
        g_micro_hash = vu1_micro_hash(v->micro);
        g_micro_dirty = false;
    }
    ++g_programs[{g_micro_hash, pc}];
    v->top = (int)vif1_top(); v->itop = (int)vif1_itop();
    // TS_VU1_CAPTURE=<dir>: keep the inputs and the outputs of the first run of each program and entry, for tests/vu1_replay
    static const char *capdir = std::getenv("TS_VU1_CAPTURE");
    static std::set<std::pair<uint64_t, uint32_t>> captured;
    static std::vector<uint8_t> pre;
    bool cap = capdir && captured.size() < 64 && !captured.count({g_micro_hash, pc});
    if (cap) {
        captured.insert({g_micro_hash, pc});
        pre.assign(v->micro, v->micro + 16384); pre.insert(pre.end(), v->data, v->data + 16384);
        uint32_t hdr[4] = {pc, (uint32_t)v->top, (uint32_t)v->itop, 0}; const uint8_t *h = (const uint8_t *)hdr; pre.insert(pre.end(), h, h + 16);
        g_kick_log.clear(); g_kick_logging = true;
    }
    static const char *interp = std::getenv("TS_VU1_INTERP");
    if (interp && std::strcmp(interp, "1") == 0) vu1_execute(v, pc, 2000000);
    else vu1_execute_compiled(v, pc, 2000000);
    if (cap) {
        g_kick_logging = false;
        char path[600]; std::snprintf(path, sizeof path, "%s/vu1_%016llx_%u", capdir, (unsigned long long)g_micro_hash, pc);
        std::string a = std::string(path) + ".in", b = std::string(path) + ".out";
        if (FILE *f = std::fopen(a.c_str(), "wb")) { std::fwrite(pre.data(), 1, pre.size(), f); std::fclose(f); }
        if (FILE *f = std::fopen(b.c_str(), "wb")) { std::fwrite(v->data, 1, 16384, f); std::fwrite(g_kick_log.data(), 1, g_kick_log.size(), f); std::fclose(f); }
    }
    if (v->hit_limit) { static int n = 0; if (n++ < 5) std::fprintf(stderr, "vu1: program at %u ran past the pair limit\n", pc); }
    vif1_set_tpc(v->tpc);
}
void vu1_xgkick(const uint8_t *data, uint32_t qa) {
    // follow the GIF tags from qa until the one with EOP, then send those quad words
    uint32_t a = qa & 0x3FF, n = 0;
    for (int guard = 0; guard < 4096; ++guard) {
        uint64_t lo; std::memcpy(&lo, data + ((a + n) & 0x3FF) * 16, 8);
        uint32_t nloop = lo & 0x7FFF, flg = (lo >> 58) & 3, nreg = lo >> 60; if (!nreg) nreg = 16;
        bool eop = (lo >> 15) & 1;
        uint32_t body = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        n += 1 + body;
        if (eop || n >= 1024) break;
    }
    if (n > 1024) n = 1024;
    // GIF keeps packet state across writes. Split only at the VU memory boundary.
    auto send = [](const uint8_t *p, uint32_t count) {
        if (g_kick_logging) g_kick_log.insert(g_kick_log.end(), p, p + count * 16);
        gif_write(p, count, 1);
    };
    const uint32_t tail = std::min(n, 1024u - a);
    send(data + a * 16, tail);
    if (tail < n) send(data, n - tail);
}
void vu1_report(FILE *f) {
    std::fprintf(f, "vu1: pairs %llu xgkicks %llu, programs run (hash entry count):", (unsigned long long)g_vu.instructions, (unsigned long long)g_vu.kicks);
    for (auto &kv : g_programs) std::fprintf(f, " %016llx@%u x%llu", (unsigned long long)kv.first.first, kv.first.second, (unsigned long long)kv.second);
    std::fprintf(f, "\n");
}
#endif

void vu1_reset(VU1 *v) {
    std::memset(v, 0, sizeof *v);
    v->vf[0][3] = 0x3F800000;
    v->q = 1.0f;
}

namespace {
inline float bf(uint32_t b) { float f; std::memcpy(&f, &b, 4); return f; }
inline uint32_t fb(float f) { uint32_t b; std::memcpy(&b, &f, 4); return b; }
inline float vin(uint32_t b) { if (!(b & 0x7F800000u)) b &= 0x80000000u; return bf(b); }

using Ctx = VU1PairContext;

// The result of one lane: the bits to store, and the flag bits of the lane.
inline uint32_t norm(float r, int lane, uint32_t &mac) {
    uint32_t b = fb(r);
    uint32_t e = (b >> 23) & 0xFF;
    if (e == 255) { b = (b & 0x80000000u) | 0x7F7FFFFFu; mac |= 1u << (15 - lane); }
    else if (e == 0) { if (b & 0x7FFFFF) mac |= 1u << (11 - lane); b &= 0x80000000u; }
    if (!(b & 0x7FFFFFFFu)) mac |= 1u << (3 - lane);
    if (b >> 31) mac |= 1u << (7 - lane);
    return b;
}
inline int lane_on(uint32_t dest, int i) { return (dest >> (3 - i)) & 1; }
}  // namespace

// A status update that keeps the sticky bits: the low 6 bits are the last result, the next 6 accumulate.
static void flags_after(VU1 *v, uint32_t mac) {
    uint32_t keep = v->status & 0xFC0u;
    v->mac = mac & 0xFFFF;
    uint32_t z = (mac & 0xF) ? 1 : 0, s = (mac & 0xF0) ? 2 : 0, u = (mac & 0xF00) ? 4 : 0, o = (mac & 0xF000) ? 8 : 0;
    uint32_t inst = z | s | u | o;
    v->status = keep | inst | (inst << 6);
}

enum { SRC_FT, SRC_BC, SRC_I, SRC_Q };
enum { DST_FD, DST_ACC, DST_FT };

template <class Fn>
static inline __attribute__((always_inline)) void fop(Ctx &c, uint32_t code, int src, int dst, bool flags, Fn f) {
    VU1 *v = c.v;
    uint32_t dest = (code >> 21) & 0xF;
    uint32_t ft = (code >> 16) & 31, fs = (code >> 11) & 31, fd = (code >> 6) & 31, bc = code & 3;
    float a[4], b[4];
    for (int i = 0; i < 4; ++i) {
        a[i] = vin(v->vf[fs][i]);
        switch (src) {
            case SRC_FT: b[i] = vin(v->vf[ft][i]); break;
            case SRC_BC: b[i] = vin(v->vf[ft][bc]); break;
            case SRC_I: b[i] = v->i_reg; break;
            default: b[i] = v->q; break;
        }
    }
    // Both sources are latched above, including broadcasts that alias the destination.
    uint32_t *d = dst == DST_ACC ? v->acc : v->vf[dst == DST_FT ? ft : fd];
    uint32_t mac = 0;
    for (int i = 0; i < 4; ++i) {
        if (!lane_on(dest, i)) continue;
        float result = f(a[i], b[i], vin(v->acc[i]), i);
        uint32_t value = norm(result, i, mac);
        if (d != v->vf[0]) d[i] = value;
    }
    if (flags) flags_after(v, mac);
}

static inline uint32_t fto_int(float f, int shift) {
    double x = (double)f * (double)(1 << shift);
    if (x >= 2147483647.0) return 0x7FFFFFFFu;
    if (x <= -2147483648.0) return 0x80000000u;
    return (uint32_t)(int32_t)x;
}

static inline __attribute__((always_inline)) void upper(Ctx &c, uint32_t code, uint32_t op, uint32_t form) {
    VU1 *v = c.v;
    uint32_t dest = (code >> 21) & 0xF;
    uint32_t ft = (code >> 16) & 31, fs = (code >> 11) & 31, fd = (code >> 6) & 31;
    auto ADD = [](float a, float b, float, int) { return a + b; };
    auto SUB = [](float a, float b, float, int) { return a - b; };
    auto MUL = [](float a, float b, float, int) { return a * b; };
    auto MADD = [](float a, float b, float acc, int) { return acc + a * b; };
    auto MSUB = [](float a, float b, float acc, int) { return acc - a * b; };
    auto MAX = [](float a, float b, float, int) { return a > b ? a : b; };
    auto MIN = [](float a, float b, float, int) { return a < b ? a : b; };
    if (op < 0x3C) {
        if (op < 0x1C) {
            int g = op >> 2;
            switch (g) {
                case 0: fop(c, code, SRC_BC, DST_FD, true, ADD); return;
                case 1: fop(c, code, SRC_BC, DST_FD, true, SUB); return;
                case 2: fop(c, code, SRC_BC, DST_FD, true, MADD); return;
                case 3: fop(c, code, SRC_BC, DST_FD, true, MSUB); return;
                case 4: fop(c, code, SRC_BC, DST_FD, false, MAX); return;
                case 5: fop(c, code, SRC_BC, DST_FD, false, MIN); return;
                default: fop(c, code, SRC_BC, DST_FD, true, MUL); return;
            }
        }
        switch (op) {
            case 0x1C: fop(c, code, SRC_Q, DST_FD, true, MUL); return;
            case 0x1D: fop(c, code, SRC_I, DST_FD, false, MAX); return;
            case 0x1E: fop(c, code, SRC_I, DST_FD, true, MUL); return;
            case 0x1F: fop(c, code, SRC_I, DST_FD, false, MIN); return;
            case 0x20: fop(c, code, SRC_Q, DST_FD, true, ADD); return;
            case 0x21: fop(c, code, SRC_Q, DST_FD, true, MADD); return;
            case 0x22: fop(c, code, SRC_I, DST_FD, true, ADD); return;
            case 0x23: fop(c, code, SRC_I, DST_FD, true, MADD); return;
            case 0x24: fop(c, code, SRC_Q, DST_FD, true, SUB); return;
            case 0x25: fop(c, code, SRC_Q, DST_FD, true, MSUB); return;
            case 0x26: fop(c, code, SRC_I, DST_FD, true, SUB); return;
            case 0x27: fop(c, code, SRC_I, DST_FD, true, MSUB); return;
            case 0x28: fop(c, code, SRC_FT, DST_FD, true, ADD); return;
            case 0x29: fop(c, code, SRC_FT, DST_FD, true, MADD); return;
            case 0x2A: fop(c, code, SRC_FT, DST_FD, true, MUL); return;
            case 0x2B: fop(c, code, SRC_FT, DST_FD, false, MAX); return;
            case 0x2C: fop(c, code, SRC_FT, DST_FD, true, SUB); return;
            case 0x2D: fop(c, code, SRC_FT, DST_FD, true, MSUB); return;
            case 0x2E: {   // OPMSUB: fd.xyz = ACC.xyz - fs.yzx * ft.zxy
                float a[3] = {vin(v->vf[fs][1]), vin(v->vf[fs][2]), vin(v->vf[fs][0])};
                float b[3] = {vin(v->vf[ft][2]), vin(v->vf[ft][0]), vin(v->vf[ft][1])};
                uint32_t mac = 0, out[3];
                for (int i = 0; i < 3; ++i) out[i] = norm(vin(v->acc[i]) - a[i] * b[i], i, mac);
                if (fd) for (int i = 0; i < 3; ++i) if (lane_on(0xE, i)) v->vf[fd][i] = out[i];
                flags_after(v, mac);
                return;
            }
            case 0x2F: fop(c, code, SRC_FT, DST_FD, false, MIN); return;
        }
        return;
    }
    // the special groups: the group is in the low two bits, the form in bits 6 to 10
    uint32_t grp = op & 3;
    switch (form) {
        case 0: fop(c, code, SRC_BC, DST_ACC, true, ADD); return;      // ADDAbc
        case 1: fop(c, code, SRC_BC, DST_ACC, true, SUB); return;      // SUBAbc
        case 2: fop(c, code, SRC_BC, DST_ACC, true, MADD); return;     // MADDAbc
        case 3: fop(c, code, SRC_BC, DST_ACC, true, MSUB); return;     // MSUBAbc
        case 6: fop(c, code, SRC_BC, DST_ACC, true, MUL); return;      // MULAbc
        case 4: case 5: {   // ITOF0 FTOI0 and the shifted forms
            static const int sh[4] = {0, 4, 12, 15};
            int s = sh[grp];
            for (int i = 0; i < 4; ++i) {
                if (!lane_on(dest, i) || ft == 0) continue;
                if (form == 4) v->vf[ft][i] = fb((float)(int32_t)v->vf[fs][i] / (float)(1 << s));
                else v->vf[ft][i] = fto_int(vin(v->vf[fs][i]), s);
            }
            return;
        }
        case 7:
            if (grp == 0) { fop(c, code, SRC_Q, DST_ACC, true, MUL); return; }   // MULAq
            if (grp == 1) {   // ABS
                for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = v->vf[fs][i] & 0x7FFFFFFFu;
                return;
            }
            if (grp == 2) { fop(c, code, SRC_I, DST_ACC, true, MUL); return; }   // MULAi
            {   // CLIP
                float w = std::fabs(vin(v->vf[ft][3]));
                float x = vin(v->vf[fs][0]), y = vin(v->vf[fs][1]), z = vin(v->vf[fs][2]);
                uint32_t b = 0;
                if (x > w) b |= 1;
                if (x < -w) b |= 2;
                if (y > w) b |= 4;
                if (y < -w) b |= 8;
                if (z > w) b |= 16;
                if (z < -w) b |= 32;
                v->clip = ((v->clip << 6) | b) & 0xFFFFFF;
                return;
            }
        case 8:
            if (grp == 0) fop(c, code, SRC_Q, DST_ACC, true, ADD);         // ADDAq
            else if (grp == 1) fop(c, code, SRC_Q, DST_ACC, true, MADD);   // MADDAq
            else if (grp == 2) fop(c, code, SRC_I, DST_ACC, true, ADD);    // ADDAi
            else fop(c, code, SRC_I, DST_ACC, true, MADD);                 // MADDAi
            return;
        case 9:
            if (grp == 0) fop(c, code, SRC_Q, DST_ACC, true, SUB);         // SUBAq
            else if (grp == 1) fop(c, code, SRC_Q, DST_ACC, true, MSUB);   // MSUBAq
            else if (grp == 2) fop(c, code, SRC_I, DST_ACC, true, SUB);    // SUBAi
            else fop(c, code, SRC_I, DST_ACC, true, MSUB);                 // MSUBAi
            return;
        case 10:
            if (grp == 0) fop(c, code, SRC_FT, DST_ACC, true, ADD);        // ADDA
            else if (grp == 1) fop(c, code, SRC_FT, DST_ACC, true, MADD);  // MADDA
            else if (grp == 2) fop(c, code, SRC_FT, DST_ACC, true, MUL);   // MULA
            return;                                                         // grp 3 is not an instruction
        case 11:
            if (grp == 0) fop(c, code, SRC_FT, DST_ACC, true, SUB);        // SUBA
            else if (grp == 1) fop(c, code, SRC_FT, DST_ACC, true, MSUB);  // MSUBA
            else if (grp == 2) {   // OPMULA
                float a[3] = {vin(v->vf[fs][1]), vin(v->vf[fs][2]), vin(v->vf[fs][0])};
                float b[3] = {vin(v->vf[ft][2]), vin(v->vf[ft][0]), vin(v->vf[ft][1])};
                uint32_t mac = 0;
                for (int i = 0; i < 3; ++i) v->acc[i] = norm(a[i] * b[i], i, mac);
                flags_after(v, mac);
            }
            return;                                                         // grp 3: NOP
    }
}

static inline __attribute__((always_inline)) void lower(Ctx &c, uint32_t code, uint32_t opc, uint32_t op11) {
    VU1 *v = c.v;
    uint32_t dest = (code >> 21) & 0xF;
    uint32_t ft = (code >> 16) & 31, fs = (code >> 11) & 31;
    uint32_t it = ft & 15, is = fs & 15, id = (code >> 6) & 15;
    int32_t imm11 = (int32_t)(code & 0x7FF); if (imm11 & 0x400) imm11 -= 0x800;
    uint32_t imm15 = (code & 0x7FF) | ((code >> 10) & 0x7800);
    uint32_t imm12 = (code & 0x7FF) | ((code >> 10) & 0x800);
    uint32_t imm24 = code & 0xFFFFFF;
    uint16_t dummy;
    auto vi_set = [&](uint32_t r, uint32_t val) { if (r) v->vi[r & 15] = (uint16_t)val; };
    auto vi_get = [&](uint32_t r) -> uint32_t { return r ? v->vi[r & 15] : 0; };
    auto mem = [&](uint32_t qa) { return (uint32_t *)(v->data + ((qa & 0x3FF) * 16)); };
    auto snap = [&](uint32_t r, int lane) -> uint32_t { return c.snap_vf[r][lane]; };
    auto fsf = [&](uint32_t reg, uint32_t sel) { return vin(c.snap_vf[reg][sel & 3]); };
    (void)dummy;
    switch (opc) {
        case 0x00: { uint32_t *m = mem(vi_get(is) + imm11); for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = m[i]; return; }   // LQ
        case 0x01: { uint32_t *m = mem(vi_get(it) + imm11); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) m[i] = snap(fs, i); return; }       // SQ
        case 0x04: { uint32_t *m = mem(vi_get(is) + imm11); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) vi_set(it, m[i]); return; }          // ILW
        case 0x05: { uint32_t *m = mem(vi_get(is) + imm11); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) m[i] = vi_get(it); return; }        // ISW
        case 0x08: vi_set(it, vi_get(is) + imm15); return;   // IADDIU
        case 0x09: vi_set(it, vi_get(is) - imm15); return;   // ISUBIU
        case 0x10: vi_set(1, (c.snap_clip & 0xFFFFFF) == imm24); return;                           // FCEQ
        case 0x11: v->clip = imm24; return;                                                          // FCSET
        case 0x12: vi_set(1, (c.snap_clip & imm24) != 0); return;                                  // FCAND
        case 0x13: vi_set(1, ((c.snap_clip | imm24) & 0xFFFFFF) == 0xFFFFFF); return;              // FCOR
        case 0x14: vi_set(it, (c.snap_status & 0xFFF) == imm12); return;                           // FSEQ
        case 0x15: v->status = (v->status & 0x3F) | (imm12 & 0xFC0); return;                       // FSSET
        case 0x16: vi_set(it, c.snap_status & imm12); return;                                      // FSAND
        case 0x17: vi_set(it, c.snap_status | imm12); return;                                      // FSOR
        case 0x18: vi_set(it, c.snap_mac == vi_get(is)); return;                                   // FMEQ
        case 0x1A: vi_set(it, c.snap_mac & vi_get(is)); return;                                    // FMAND
        case 0x1B: vi_set(it, c.snap_mac | vi_get(is)); return;                                    // FMOR
        case 0x1C: vi_set(it, c.snap_clip & 0xFFF); return;                                        // FCGET
        case 0x20: c.branch = true; c.target = (uint32_t)imm11; return;              // B (relative, fixed by the caller)
        case 0x21: vi_set(it, 0); c.branch = true; c.target = (uint32_t)imm11; return;             // BAL (link set by the caller)
        case 0x24: c.branch = true; c.absolute = true; c.target = vi_get(is); return;                    // JR (absolute)
        case 0x25: c.branch = true; c.absolute = true; c.target = vi_get(is); return;                    // JALR
        case 0x28: if (vi_get(it) == vi_get(is)) { c.branch = true; c.target = (uint32_t)imm11; } return;   // IBEQ
        case 0x29: if (vi_get(it) != vi_get(is)) { c.branch = true; c.target = (uint32_t)imm11; } return;   // IBNE
        case 0x2C: if ((int16_t)vi_get(is) < 0) { c.branch = true; c.target = (uint32_t)imm11; } return;    // IBLTZ
        case 0x2D: if ((int16_t)vi_get(is) > 0) { c.branch = true; c.target = (uint32_t)imm11; } return;    // IBGTZ
        case 0x2E: if ((int16_t)vi_get(is) <= 0) { c.branch = true; c.target = (uint32_t)imm11; } return;   // IBLEZ
        case 0x2F: if ((int16_t)vi_get(is) >= 0) { c.branch = true; c.target = (uint32_t)imm11; } return;   // IBGEZ
        case 0x40: break;
        default: { static int n = 0; if (n++ < 10) std::fprintf(stderr, "vu1: lower opcode 0x%02x not served (word 0x%08x)\n", opc, code); return; }
    }
    uint32_t low6 = op11 & 0x3F;
    uint32_t fsfs = (code >> 21) & 3, ftfs = (code >> 23) & 3;
    switch (low6) {
        case 0x30: vi_set(id, vi_get(is) + vi_get(it)); return;   // IADD
        case 0x31: vi_set(id, vi_get(is) - vi_get(it)); return;   // ISUB
        case 0x32: { int32_t k = (code >> 6) & 31; if (k & 16) k -= 32; vi_set(it, vi_get(is) + k); return; }   // IADDI
        case 0x34: vi_set(id, vi_get(is) & vi_get(it)); return;   // IAND
        case 0x35: vi_set(id, vi_get(is) | vi_get(it)); return;   // IOR
    }
    switch (op11) {
        case 0x33C: for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = snap(fs, i); return;   // MOVE
        case 0x33D: {   // MR32
            uint32_t t[4] = {snap(fs, 1), snap(fs, 2), snap(fs, 3), snap(fs, 0)};
            for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = t[i];
            return;
        }
        case 0x37C: { uint32_t *m = mem(vi_get(is)); for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = m[i]; vi_set(is, vi_get(is) + 1); return; }   // LQI
        case 0x37D: { uint32_t *m = mem(vi_get(it)); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) m[i] = snap(fs, i); vi_set(it, vi_get(it) + 1); return; }       // SQI
        case 0x37E: { vi_set(is, vi_get(is) - 1); uint32_t *m = mem(vi_get(is)); for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = m[i]; return; } // LQD
        case 0x37F: { vi_set(it, vi_get(it) - 1); uint32_t *m = mem(vi_get(it)); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) m[i] = snap(fs, i); return; }       // SQD
        case 0x3BC: {   // DIV
            float a = fsf(fs, fsfs), b = fsf(ft, ftfs);
            v->status &= ~0x30u;
            if (b == 0.0f) {
                if (a == 0.0f) v->status |= 0x10 | 0x400; else v->status |= 0x20 | 0x800;
                v->q = bf(((fb(a) ^ fb(b)) & 0x80000000u) | 0x7F7FFFFFu);
            } else { v->q = a / b; uint32_t m = 0; v->q = bf(norm(v->q, 0, m)); }
            return;
        }
        case 0x3BD: {   // SQRT
            float b = fsf(ft, ftfs);
            v->status &= ~0x30u;
            if (b < 0.0f) v->status |= 0x10 | 0x400;
            v->q = std::sqrt(std::fabs(b));
            return;
        }
        case 0x3BE: {   // RSQRT
            float a = fsf(fs, fsfs), b = fsf(ft, ftfs);
            v->status &= ~0x30u;
            if (b == 0.0f) { v->status |= (a == 0.0f ? 0x10 | 0x400 : 0x20 | 0x800); v->q = bf(((fb(a) ^ fb(b)) & 0x80000000u) | 0x7F7FFFFFu); }
            else { if (b < 0.0f) v->status |= 0x10 | 0x400; v->q = a / std::sqrt(std::fabs(b)); uint32_t m = 0; v->q = bf(norm(v->q, 0, m)); }
            return;
        }
        case 0x3BF: return;   // WAITQ
        case 0x3FC: vi_set(it, c.snap_vf[fs][fsfs] & 0xFFFF); return;   // MTIR
        case 0x3FD: for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = (uint32_t)(int32_t)(int16_t)vi_get(is); return;   // MFIR
        case 0x3FE: { uint32_t *m = mem(vi_get(is)); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) vi_set(it, m[i]); return; }      // ILWR
        case 0x3FF: { uint32_t *m = mem(vi_get(is)); for (int i = 0; i < 4; ++i) if (lane_on(dest, i)) m[i] = vi_get(it); return; }    // ISWR
        case 0x43C: {   // RNEXT
            uint32_t x = ((v->r >> 4) ^ (v->r >> 22)) & 1;
            v->r = 0x3F800000u | (((v->r << 1) | x) & 0x7FFFFF);
            for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = v->r;
            return;
        }
        case 0x43D: for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = v->r; return;   // RGET
        case 0x43E: v->r = 0x3F800000u | (c.snap_vf[fs][fsfs] & 0x7FFFFF); return;                         // RINIT
        case 0x43F: v->r = 0x3F800000u | ((v->r ^ c.snap_vf[fs][fsfs]) & 0x7FFFFF); return;                // RXOR
        case 0x67C: for (int i = 0; i < 4; ++i) if (lane_on(dest, i) && ft) v->vf[ft][i] = fb(v->p); return;   // MFP
        case 0x6BC: vi_set(it, (uint32_t)v->top); return;    // XTOP
        case 0x6BD: vi_set(it, (uint32_t)v->itop); return;   // XITOP
        case 0x6FC: ++v->kicks; vu1_xgkick(v->data, vi_get(is)); return;   // XGKICK
        case 0x73C: { float x = fsf(fs, 0), y = fsf(fs, 1), z = fsf(fs, 2); v->p = x * x + y * y + z * z; return; }                     // ESADD
        case 0x73D: { float x = fsf(fs, 0), y = fsf(fs, 1), z = fsf(fs, 2); float s = x * x + y * y + z * z; v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF); return; }   // ERSADD
        case 0x73E: { float x = fsf(fs, 0), y = fsf(fs, 1), z = fsf(fs, 2); v->p = std::sqrt(x * x + y * y + z * z); return; }          // ELENG
        case 0x73F: { float x = fsf(fs, 0), y = fsf(fs, 1), z = fsf(fs, 2); float s = std::sqrt(x * x + y * y + z * z); v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF); return; }   // ERLENG
        case 0x77C: { float x = fsf(fs, 0), y = fsf(fs, 1); v->p = std::atan2(y, x) * 0.0f + std::atan(x == 0 ? 0.0f : y / x); return; }   // EATANxy (approximation)
        case 0x77D: { float x = fsf(fs, 0), z = fsf(fs, 2); v->p = std::atan(x == 0 ? 0.0f : z / x); return; }                           // EATANxz
        case 0x77E: v->p = fsf(fs, 0) + fsf(fs, 1) + fsf(fs, 2) + fsf(fs, 3); return;                                                  // ESUM
        case 0x7BC: v->p = std::sqrt(std::fabs(fsf(fs, fsfs))); return;                                                                 // ESQRT
        case 0x7BD: { float s = std::sqrt(std::fabs(fsf(fs, fsfs))); v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF); return; }              // ERSQRT
        case 0x7BE: { float s = fsf(fs, fsfs); v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF); return; }                                     // ERCPR
        case 0x7BF: return;                                                                                                              // WAITP
        case 0x7FC: v->p = std::sin(fsf(fs, fsfs)); return;                                                                              // ESIN
        case 0x7FD: v->p = std::atan(fsf(fs, fsfs)); return;                                                                             // EATAN
        case 0x7FE: v->p = std::exp(-fsf(fs, fsfs)); return;                                                                             // EEXP
        default: { static int n = 0; if (n++ < 10) std::fprintf(stderr, "vu1: lower special 0x%03x not served (word 0x%08x)\n", op11, code); return; }
    }
    (void)ftfs;
}

// Compare the instruction itself so partial MPG writes, resets and direct
// micro-memory writes all invalidate exactly the affected pair.
struct DecodedPair {
    uint32_t lo, hi;
    uint16_t special;
    uint8_t upper, form, lower, fs, ft;
};

static const DecodedPair &decode(const VU1 &v, uint32_t pc) {
    static thread_local DecodedPair cache[2048]{};
    auto &p = cache[pc];
    uint32_t lo, hi;
    std::memcpy(&lo, v.micro + pc * 8, 4);
    std::memcpy(&hi, v.micro + pc * 8 + 4, 4);
    if (p.lo != lo || p.hi != hi) {
        p = {lo, hi, uint16_t(lo & 2047), uint8_t(hi & 63), uint8_t((hi >> 6) & 31),
             uint8_t(lo >> 25), uint8_t((lo >> 11) & 31), uint8_t((lo >> 16) & 31)};
    }
    return p;
}

template <bool Static, uint32_t Lo = 0, uint32_t Hi = 0, uint32_t Upper = 0,
          uint32_t Form = 0, uint32_t Lower = 0, uint32_t Special = 0>
static inline __attribute__((always_inline)) void pair(Ctx &c, uint32_t pc) {
    VU1 *v = c.v;
    DecodedPair p{Lo, Hi, Special, Upper, Form, Lower, uint8_t((Lo >> 11) & 31), uint8_t((Lo >> 16) & 31)};
    if constexpr (!Static) p = decode(*v, pc);
    const auto lo = p.lo, hi = p.hi;
    if (!(hi & 0x80000000u) && (p.lower == 1 || p.lower == 0x40)) {
        // Lower vector operands can only read fs and ft from the old state.
        const auto fs = p.fs, ft = p.ft;
        std::memcpy(c.snap_vf[fs], v->vf[fs], sizeof v->vf[fs]);
        if (ft != fs && p.lower == 0x40) std::memcpy(c.snap_vf[ft], v->vf[ft], sizeof v->vf[ft]);
    }
    c.snap_mac = v->mac; c.snap_status = v->status; c.snap_clip = v->clip;
    c.branch = false; c.absolute = false;
    c.lower_word = lo; c.upper_word = hi;
    if (hi & 0x80000000u) v->i_reg = vin(lo);
    upper(c, hi, p.upper, p.form);
    if (!(hi & 0x80000000u) && lo != 0x8000033cu) lower(c, lo, p.lower, p.special);
}

#ifdef TS_VU1_GENERATED
#include TS_VU1_GENERATED
#else
const std::span<const VU1CompiledProgram> vu1_compiled_programs{};
#endif

static void execute(VU1 *v, uint32_t pc, uint64_t max_pairs, const VU1CompiledProgram *program) {
    Ctx c;
    c.v = v;
    bool pending = false; uint32_t pend_tgt = 0;
    int end_in = -1;   // pairs left to run after the one with the E bit
    v->hit_limit = false;
    for (uint64_t n = 0; n < max_pairs; ++n) {
        pc &= 0x7FF;
        if (program && pc - program->entry < program->words.size()) program->step(c, pc);
        else {
            program = nullptr;
            pair<false>(c, pc);
        }
        v->vf[0][0] = v->vf[0][1] = v->vf[0][2] = 0; v->vf[0][3] = 0x3F800000u;
        v->vi[0] = 0;
        ++v->instructions;
        bool new_branch = false; uint32_t new_tgt = 0;
        if (c.branch && !pending) {
            uint32_t opc = c.lower_word >> 25;
            new_tgt = c.absolute ? (c.target & 0x7FF) : (uint32_t)((int32_t)pc + 1 + (int32_t)c.target) & 0x7FF;
            if (opc == 0x21 || opc == 0x25) v->vi[(c.lower_word >> 16) & 15] = (uint16_t)(pc + 2);
            new_branch = true;
        }
        if (end_in == 0) { v->tpc = pending ? pend_tgt : pc + 1; return; }
        if (end_in > 0) --end_in;
        if (pending) { pc = pend_tgt; pending = false; } else pc = pc + 1;
        if (new_branch) { pending = true; pend_tgt = new_tgt; }
        if ((c.upper_word & 0x40000000u) && end_in < 0) end_in = 0;
    }
    v->hit_limit = true;
    v->tpc = pc;
}

void vu1_execute(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    execute(v, pc, max_pairs, nullptr);
}

bool vu1_execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    const auto *program = max_pairs ? vu1_lookup_compiled(*v, pc) : nullptr;
    execute(v, pc, max_pairs, program);
    return program != nullptr;
}
