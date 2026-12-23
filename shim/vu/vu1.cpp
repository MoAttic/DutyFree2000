// SPDX-License-Identifier: GPL-3.0-or-later
// The VU1 interpreter, stage B. It runs any program the game sends by MPG, as the reference of
// RECOMP.md. Each instruction word is an upper and a lower half. The upper half runs first on the
// live registers. The lower half reads the registers as they stood before the pair. Floats follow
// the VU: no infinity or NaN (an overflow gives the largest finite value), a denormal is zero, and
// the MAC, status and clip flags are kept.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#if defined(__aarch64__) || defined(__arm__) || defined(__i386__) || defined(_M_IX86)
#ifndef SIMDE_ENABLE_NATIVE_ALIASES
#define SIMDE_ENABLE_NATIVE_ALIASES
#endif
#include <simde/x86/sse4.1.h>
#else
#include <smmintrin.h>
#endif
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
VU1 *vu1_get() {
    return &g_vu;
}

#ifndef VU1_NO_SHIM
#include "shim.h"
#include "sys/sys_diagnostics.h"
static std::map<std::pair<uint64_t, uint32_t>, uint64_t>
    g_programs; // (hash of micro memory, entry) to count
static uint64_t g_micro_hash = 0;
static std::vector<uint8_t> g_kick_log;
static bool g_kick_logging = false;
static bool g_micro_dirty = true;
static void vu1_decode_trusted(const uint8_t *micro);
static void vu1_run_trusted(VU1 *v, uint32_t pc, uint64_t max_pairs, bool force_interp);
void vu1_micro_touched() {
    g_micro_dirty = true;
}
void vu1_run(uint32_t pc) {
    VU1 *v = &g_vu;
    if (g_micro_dirty) {
        g_micro_hash = vu1_micro_hash(v->micro);
        vu1_decode_trusted(v->micro);
        g_micro_dirty = false;
    }
    ++g_programs[{g_micro_hash, pc}];
    v->top = (int)vif1_top();
    v->itop = (int)vif1_itop();
    // A capture folder in the diagnostics keeps the inputs and the outputs of the first run of each
    // program and entry, for tests/vu1_replay
    const auto &diag = dfs::sys::diagnostics();
    const char *capdir = diag.vu1_capture_dir.empty() ? nullptr : diag.vu1_capture_dir.c_str();
    static std::set<std::pair<uint64_t, uint32_t>> captured;
    static std::vector<uint8_t> pre;
    bool cap = capdir && captured.size() < 64 && !captured.count({g_micro_hash, pc});
    if (cap) {
        captured.insert({g_micro_hash, pc});
        pre.assign(v->micro, v->micro + 16384);
        pre.insert(pre.end(), v->data, v->data + 16384);
        uint32_t hdr[4] = {pc, (uint32_t)v->top, (uint32_t)v->itop, 0};
        const uint8_t *h = (const uint8_t *)hdr;
        pre.insert(pre.end(), h, h + 16);
        g_kick_log.clear();
        g_kick_logging = true;
    }
    vu1_run_trusted(v, pc, 2000000, diag.vu1_interpret_only);
    if (cap) {
        g_kick_logging = false;
        char path[600];
        std::snprintf(path, sizeof path, "%s/vu1_%016llx_%u", capdir,
                      (unsigned long long)g_micro_hash, pc);
        std::string a = std::string(path) + ".in", b = std::string(path) + ".out";
        if (FILE *f = std::fopen(a.c_str(), "wb")) {
            std::fwrite(pre.data(), 1, pre.size(), f);
            std::fclose(f);
        }
        if (FILE *f = std::fopen(b.c_str(), "wb")) {
            std::fwrite(v->data, 1, 16384, f);
            std::fwrite(g_kick_log.data(), 1, g_kick_log.size(), f);
            std::fclose(f);
        }
    }
    if (v->hit_limit) {
        static int n = 0;
        if (n++ < 5)
            std::fprintf(stderr, "vu1: program at %u ran past the pair limit\n", pc);
    }
    vif1_set_tpc(v->tpc);
}
void vu1_xgkick(const uint8_t *data, uint32_t qa) {
    // follow the GIF tags from qa until the one with EOP, then send those quad words
    uint32_t a = qa & 0x3FF, n = 0;
    for (int guard = 0; guard < 4096; ++guard) {
        uint64_t lo;
        std::memcpy(&lo, data + ((a + n) & 0x3FF) * 16, 8);
        uint32_t nloop = lo & 0x7FFF, flg = (lo >> 58) & 3, nreg = lo >> 60;
        if (!nreg)
            nreg = 16;
        bool eop = (lo >> 15) & 1;
        uint32_t body = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        n += 1 + body;
        if (eop || n >= 1024)
            break;
    }
    if (n > 1024)
        n = 1024;
    // GIF keeps packet state across writes. Split only at the VU memory boundary.
    auto send = [](const uint8_t *p, uint32_t count) {
        if (g_kick_logging)
            g_kick_log.insert(g_kick_log.end(), p, p + count * 16);
        gif_write(p, count, 1);
    };
    const uint32_t tail = std::min(n, 1024u - a);
    send(data + a * 16, tail);
    if (tail < n)
        send(data, n - tail);
}
void vu1_report(FILE *f) {
    std::fprintf(f, "vu1: pairs %llu xgkicks %llu, programs run (hash entry count):",
                 (unsigned long long)g_vu.instructions, (unsigned long long)g_vu.kicks);
    for (auto &kv : g_programs)
        std::fprintf(f, " %016llx@%u x%llu", (unsigned long long)kv.first.first, kv.first.second,
                     (unsigned long long)kv.second);
    std::fprintf(f, "\n");
}
#endif

void vu1_reset(VU1 *v) {
    std::memset(v, 0, sizeof *v);
    v->vf[0][3] = 0x3F800000;
    v->q = 1.0f;
#ifndef VU1_NO_SHIM
    if (v == &g_vu)
        g_micro_dirty = true;
#endif
}

namespace {
inline float bf(uint32_t b) {
    float f;
    std::memcpy(&f, &b, 4);
    return f;
}
inline uint32_t fb(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
}
inline float vin(uint32_t b) {
    if (!(b & 0x7F800000u))
        b &= 0x80000000u;
    return bf(b);
}

using Ctx = VU1PairContext;

alignas(16) constexpr uint32_t kDestMask[16][4] = {
    {0u, 0u, 0u, 0u},   {0u, 0u, 0u, ~0u},   {0u, 0u, ~0u, 0u},   {0u, 0u, ~0u, ~0u},
    {0u, ~0u, 0u, 0u},  {0u, ~0u, 0u, ~0u},  {0u, ~0u, ~0u, 0u},  {0u, ~0u, ~0u, ~0u},
    {~0u, 0u, 0u, 0u},  {~0u, 0u, 0u, ~0u},  {~0u, 0u, ~0u, 0u},  {~0u, 0u, ~0u, ~0u},
    {~0u, ~0u, 0u, 0u}, {~0u, ~0u, 0u, ~0u}, {~0u, ~0u, ~0u, 0u}, {~0u, ~0u, ~0u, ~0u},
};
constexpr uint8_t kRev4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};

inline __m128 vin4_clean_or_mark(const uint32_t *p, uint32_t &clean_mask, uint32_t bit) {
    const __m128i raw = _mm_load_si128(reinterpret_cast<const __m128i *>(p));
    const __m128i abs_v = _mm_and_si128(raw, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i is_denorm = _mm_and_si128(_mm_cmpgt_epi32(abs_v, _mm_setzero_si128()),
                                            _mm_cmpgt_epi32(_mm_set1_epi32(0x00800000), abs_v));
    if (__builtin_expect(_mm_testz_si128(is_denorm, is_denorm), 1)) {
        clean_mask |= bit;
        return _mm_castsi128_ps(raw);
    }
    const __m128i sign_only = _mm_and_si128(raw, _mm_set1_epi32(int(0x80000000u)));
    return _mm_castsi128_ps(
        _mm_or_si128(_mm_andnot_si128(is_denorm, raw), _mm_and_si128(is_denorm, sign_only)));
}

inline __m128 vin4(const uint32_t *p) {
    const __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p));
    const __m128i zero_exp =
        _mm_cmpeq_epi32(_mm_and_si128(raw, _mm_set1_epi32(0x7F800000)), _mm_setzero_si128());
    const __m128i sign_only = _mm_and_si128(raw, _mm_set1_epi32(int(0x80000000u)));
    const __m128i cleaned =
        _mm_or_si128(_mm_andnot_si128(zero_exp, raw), _mm_and_si128(zero_exp, sign_only));
    return _mm_castsi128_ps(cleaned);
}

// The result of one lane: the bits to store, and the flag bits of the lane.
inline uint32_t norm(float r, int lane, uint32_t &mac) {
    uint32_t b = fb(r);
    uint32_t e = (b >> 23) & 0xFF;
    if (e == 255) {
        b = (b & 0x80000000u) | 0x7F7FFFFFu;
        mac |= 1u << (15 - lane);
    } else if (e == 0) {
        if (b & 0x7FFFFF)
            mac |= 1u << (11 - lane);
        b &= 0x80000000u;
    }
    if (!(b & 0x7FFFFFFFu))
        mac |= 1u << (3 - lane);
    if (b >> 31)
        mac |= 1u << (7 - lane);
    return b;
}
inline int lane_on(uint32_t dest, int i) {
    return (dest >> (3 - i)) & 1;
}
} // namespace

// A status update that keeps the sticky bits: the low 6 bits are the last result, the next 6
// accumulate.
static inline void flags_after(VU1 *v, uint32_t mac) {
    uint32_t keep = v->status & 0xFC0u;
    v->mac = mac & 0xFFFF;
    uint32_t z = (mac & 0xF) ? 1 : 0, s = (mac & 0xF0) ? 2 : 0, u = (mac & 0xF00) ? 4 : 0,
             o = (mac & 0xF000) ? 8 : 0;
    uint32_t inst = z | s | u | o;
    v->status = keep | inst | (inst << 6);
}

static inline void norm4_store_slow(VU1 *v, __m128 vres, uint32_t dest, uint32_t *d, bool write_dst,
                                    bool flags) {
    alignas(16) float tmp[4];
    _mm_store_ps(tmp, vres);
    uint32_t mac = 0;
    for (int i = 0; i < 4; ++i) {
        if (!lane_on(dest, i))
            continue;
        uint32_t value = norm(tmp[i], i, mac);
        if (write_dst)
            d[i] = value;
    }
    if (flags)
        flags_after(v, mac);
}

static inline bool norm4_store_noflags(__m128 vres, uint32_t dest, uint32_t *d, bool write_dst) {
    const __m128i bi = _mm_castps_si128(vres);
    const __m128i abs_b = _mm_and_si128(bi, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i not_normal = _mm_cmpgt_epi32(_mm_set1_epi32(0x01000000),
                                               _mm_add_epi32(abs_b, _mm_set1_epi32(0x00800000)));
    const __m128i any_special =
        _mm_andnot_si128(_mm_cmpeq_epi32(abs_b, _mm_setzero_si128()), not_normal);
    if (dest == 0xFu) {
        if (__builtin_expect(_mm_testz_si128(any_special, any_special), 1)) {
            if (write_dst)
                _mm_store_si128(reinterpret_cast<__m128i *>(d), bi);
            return true;
        }
        return false;
    }
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[dest]));
    if (__builtin_expect(_mm_testz_si128(any_special, dmask), 1)) {
        if (write_dst) {
            const __m128i old = _mm_load_si128(reinterpret_cast<const __m128i *>(d));
            _mm_store_si128(reinterpret_cast<__m128i *>(d), _mm_blendv_epi8(old, bi, dmask));
        }
        return true;
    }
    return false;
}

static inline void norm4_store(VU1 *v, __m128 vres, uint32_t dest, uint32_t *d, bool write_dst,
                               bool flags) {
    const __m128i bi = _mm_castps_si128(vres);
    const __m128i abs_b = _mm_and_si128(bi, _mm_set1_epi32(0x7FFFFFFF));
    const __m128i is_zero = _mm_cmpeq_epi32(abs_b, _mm_setzero_si128());
    const __m128i not_normal = _mm_cmpgt_epi32(_mm_set1_epi32(0x01000000),
                                               _mm_add_epi32(abs_b, _mm_set1_epi32(0x00800000)));
    const __m128i any_special = _mm_andnot_si128(is_zero, not_normal);
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[dest]));
    if (__builtin_expect(_mm_testz_si128(any_special, dmask), 1)) {
        if (write_dst) {
            if (dest == 0xFu) {
                _mm_store_si128(reinterpret_cast<__m128i *>(d), bi);
            } else {
                const __m128i old = _mm_load_si128(reinterpret_cast<const __m128i *>(d));
                _mm_store_si128(reinterpret_cast<__m128i *>(d), _mm_blendv_epi8(old, bi, dmask));
            }
        }
        if (flags) {
            const uint32_t z_bits = kRev4[_mm_movemask_ps(_mm_castsi128_ps(is_zero))] & dest;
            const uint32_t s_bits = kRev4[_mm_movemask_ps(vres)] & dest;
            v->mac = z_bits | (s_bits << 4);
            const uint32_t inst = (z_bits ? 1u : 0u) | (s_bits ? 2u : 0u);
            v->status = (v->status & 0xFC0u) | inst | (inst << 6);
        }
        return;
    }
    norm4_store_slow(v, vres, dest, d, write_dst, flags);
}

enum { SRC_FT, SRC_BC, SRC_I, SRC_Q };
enum { DST_FD, DST_ACC, DST_FT };
enum { FOP_ADD, FOP_SUB, FOP_MUL, FOP_MADD, FOP_MSUB, FOP_MAX, FOP_MIN };

static inline void fop_simd(VU1 *v, uint32_t dest, uint32_t fs, uint32_t ft, uint32_t fd,
                            uint32_t bc, int src, int dst, bool flags, int op) {
    const __m128 va = vin4(v->vf[fs]);
    __m128 vb;
    switch (src) {
    case SRC_FT:
        vb = vin4(v->vf[ft]);
        break;
    case SRC_BC:
        vb = _mm_set1_ps(vin(v->vf[ft][bc]));
        break;
    case SRC_I:
        vb = _mm_set1_ps(v->i_reg);
        break;
    default:
        vb = _mm_set1_ps(v->q);
        break;
    }
    __m128 vres;
    switch (op) {
    case FOP_ADD:
        vres = _mm_add_ps(va, vb);
        break;
    case FOP_SUB:
        vres = _mm_sub_ps(va, vb);
        break;
    case FOP_MUL:
        vres = _mm_mul_ps(va, vb);
        break;
    case FOP_MADD:
        vres = _mm_add_ps(vin4(v->acc), _mm_mul_ps(va, vb));
        break;
    case FOP_MSUB:
        vres = _mm_sub_ps(vin4(v->acc), _mm_mul_ps(va, vb));
        break;
    case FOP_MAX:
        vres = _mm_blendv_ps(vb, va, _mm_cmpgt_ps(va, vb));
        break;
    default:
        vres = _mm_blendv_ps(vb, va, _mm_cmplt_ps(va, vb));
        break;
    }
    uint32_t *d = dst == DST_ACC ? v->acc : v->vf[dst == DST_FT ? ft : fd];
    const bool write_dst = (dst == DST_ACC) || (d != v->vf[0]);
    norm4_store(v, vres, dest, d, write_dst, flags);
}

static inline uint32_t fto_int(float f, int shift) {
    double x = (double)f * (double)(1 << shift);
    if (x >= 2147483647.0)
        return 0x7FFFFFFFu;
    if (x <= -2147483648.0)
        return 0x80000000u;
    return (uint32_t)(int32_t)x;
}

static inline void do_itof(VU1 *v, uint32_t dest, uint32_t fs, uint32_t ft, uint32_t grp) {
    if (!ft || !dest)
        return;
    static constexpr float kInvScale[4] = {1.0f, 1.0f / 16.0f, 1.0f / 4096.0f, 1.0f / 32768.0f};
    const __m128i raw = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v->vf[fs]));
    __m128 f = _mm_cvtepi32_ps(raw);
    if (grp)
        f = _mm_mul_ps(f, _mm_set1_ps(kInvScale[grp]));
    const __m128i out = _mm_castps_si128(f);
    if (dest == 0xFu) {
        _mm_storeu_si128(reinterpret_cast<__m128i *>(v->vf[ft]), out);
    } else {
        const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v->vf[ft]));
        const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[dest]));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(v->vf[ft]), _mm_blendv_epi8(old, out, dmask));
    }
}

static inline void do_ftoi_v(VU1 *v, uint32_t dest, uint32_t fs, uint32_t ft, uint32_t grp,
                             __m128 vf) {
    if (!ft || !dest)
        return;
    static constexpr int kShift[4] = {0, 4, 12, 15};
    static constexpr float kScale[4] = {1.0f, 16.0f, 4096.0f, 32768.0f};
    const __m128 scaled = grp ? _mm_mul_ps(vf, _mm_set1_ps(kScale[grp])) : vf;
    const __m128i dmask = _mm_load_si128(reinterpret_cast<const __m128i *>(kDestMask[dest]));
    const __m128 in_lo = _mm_cmpge_ps(scaled, _mm_set1_ps(-2147483648.0f));
    const __m128 in_hi = _mm_cmplt_ps(scaled, _mm_set1_ps(2147483648.0f));
    const __m128i ok = _mm_castps_si128(_mm_and_ps(in_lo, in_hi));
    if (__builtin_expect(_mm_testz_si128(_mm_andnot_si128(ok, dmask), dmask), 1)) {
        const __m128i iv = _mm_cvttps_epi32(scaled);
        if (dest == 0xFu) {
            _mm_storeu_si128(reinterpret_cast<__m128i *>(v->vf[ft]), iv);
        } else {
            const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i *>(v->vf[ft]));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(v->vf[ft]),
                             _mm_blendv_epi8(old, iv, dmask));
        }
        return;
    }
    const int s = kShift[grp];
    for (int i = 0; i < 4; ++i)
        if (lane_on(dest, i))
            v->vf[ft][i] = fto_int(vin(v->vf[fs][i]), s);
}

static inline void do_ftoi(VU1 *v, uint32_t dest, uint32_t fs, uint32_t ft, uint32_t grp) {
    if (!ft || !dest)
        return;
    do_ftoi_v(v, dest, fs, ft, grp, vin4(v->vf[fs]));
}

static inline void do_clip(VU1 *v, uint32_t fs, uint32_t ft) {
    const float w = std::fabs(vin(v->vf[ft][3]));
    const float x = vin(v->vf[fs][0]), y = vin(v->vf[fs][1]), z = vin(v->vf[fs][2]);
    uint32_t b = 0;
    if (x > w)
        b |= 1;
    if (x < -w)
        b |= 2;
    if (y > w)
        b |= 4;
    if (y < -w)
        b |= 8;
    if (z > w)
        b |= 16;
    if (z < -w)
        b |= 32;
    v->clip = ((v->clip << 6) | b) & 0xFFFFFF;
}

static inline void do_clip_clean(VU1 *v, uint32_t fs, uint32_t ft, uint32_t vf_clean) {
    const float w = std::fabs((vf_clean & (1u << ft)) ? bf(v->vf[ft][3]) : vin(v->vf[ft][3]));
    const bool fs_ok = (vf_clean & (1u << fs)) != 0;
    const float x = fs_ok ? bf(v->vf[fs][0]) : vin(v->vf[fs][0]);
    const float y = fs_ok ? bf(v->vf[fs][1]) : vin(v->vf[fs][1]);
    const float z = fs_ok ? bf(v->vf[fs][2]) : vin(v->vf[fs][2]);
    uint32_t b = 0;
    if (x > w)
        b |= 1;
    if (x < -w)
        b |= 2;
    if (y > w)
        b |= 4;
    if (y < -w)
        b |= 8;
    if (z > w)
        b |= 16;
    if (z < -w)
        b |= 32;
    v->clip = ((v->clip << 6) | b) & 0xFFFFFF;
}

static inline void upper(Ctx &c, uint32_t code, uint32_t op, uint32_t form) {
    VU1 *v = c.v;
    const uint32_t dest = (code >> 21) & 0xF;
    const uint32_t ft = (code >> 16) & 31, fs = (code >> 11) & 31, fd = (code >> 6) & 31,
                   bc = code & 3;
    if (op < 0x3C) {
        if (op < 0x1C) {
            switch (op >> 2) {
            case 0:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, true, FOP_ADD);
                return;
            case 1:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, true, FOP_SUB);
                return;
            case 2:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, true, FOP_MADD);
                return;
            case 3:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, true, FOP_MSUB);
                return;
            case 4:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, false, FOP_MAX);
                return;
            case 5:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, false, FOP_MIN);
                return;
            default:
                fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_FD, true, FOP_MUL);
                return;
            }
        }
        switch (op) {
        case 0x1C:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_FD, true, FOP_MUL);
            return;
        case 0x1D:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, false, FOP_MAX);
            return;
        case 0x1E:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, true, FOP_MUL);
            return;
        case 0x1F:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, false, FOP_MIN);
            return;
        case 0x20:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_FD, true, FOP_ADD);
            return;
        case 0x21:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_FD, true, FOP_MADD);
            return;
        case 0x22:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, true, FOP_ADD);
            return;
        case 0x23:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, true, FOP_MADD);
            return;
        case 0x24:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_FD, true, FOP_SUB);
            return;
        case 0x25:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_FD, true, FOP_MSUB);
            return;
        case 0x26:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, true, FOP_SUB);
            return;
        case 0x27:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_FD, true, FOP_MSUB);
            return;
        case 0x28:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, true, FOP_ADD);
            return;
        case 0x29:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, true, FOP_MADD);
            return;
        case 0x2A:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, true, FOP_MUL);
            return;
        case 0x2B:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, false, FOP_MAX);
            return;
        case 0x2C:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, true, FOP_SUB);
            return;
        case 0x2D:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, true, FOP_MSUB);
            return;
        case 0x2E: { // OPMSUB: fd.xyz = ACC.xyz - fs.yzx * ft.zxy
            float a[3] = {vin(v->vf[fs][1]), vin(v->vf[fs][2]), vin(v->vf[fs][0])};
            float b[3] = {vin(v->vf[ft][2]), vin(v->vf[ft][0]), vin(v->vf[ft][1])};
            uint32_t mac = 0, out[3];
            for (int i = 0; i < 3; ++i)
                out[i] = norm(vin(v->acc[i]) - a[i] * b[i], i, mac);
            if (fd)
                for (int i = 0; i < 3; ++i)
                    v->vf[fd][i] = out[i];
            flags_after(v, mac);
            return;
        }
        case 0x2F:
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_FD, false, FOP_MIN);
            return;
        }
        return;
    }
    // the special groups: the group is in the low two bits, the form in bits 6 to 10
    uint32_t grp = op & 3;
    switch (form) {
    case 0:
        fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_ACC, true, FOP_ADD);
        return; // ADDAbc
    case 1:
        fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_ACC, true, FOP_SUB);
        return; // SUBAbc
    case 2:
        fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_ACC, true, FOP_MADD);
        return; // MADDAbc
    case 3:
        fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_ACC, true, FOP_MSUB);
        return; // MSUBAbc
    case 6:
        fop_simd(v, dest, fs, ft, fd, bc, SRC_BC, DST_ACC, true, FOP_MUL);
        return; // MULAbc
    case 4:
        do_itof(v, dest, fs, ft, grp);
        return;
    case 5:
        do_ftoi(v, dest, fs, ft, grp);
        return;
    case 7:
        if (grp == 0) {
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_ACC, true, FOP_MUL);
            return;
        } // MULAq
        if (grp == 1) { // ABS
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i) && ft)
                    v->vf[ft][i] = v->vf[fs][i] & 0x7FFFFFFFu;
            return;
        }
        if (grp == 2) {
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_ACC, true, FOP_MUL);
            return;
        } // MULAi
        do_clip(v, fs, ft);
        return;
    case 8:
        if (grp == 0)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_ACC, true, FOP_ADD); // ADDAq
        else if (grp == 1)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_ACC, true, FOP_MADD); // MADDAq
        else if (grp == 2)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_ACC, true, FOP_ADD); // ADDAi
        else
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_ACC, true, FOP_MADD); // MADDAi
        return;
    case 9:
        if (grp == 0)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_ACC, true, FOP_SUB); // SUBAq
        else if (grp == 1)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_Q, DST_ACC, true, FOP_MSUB); // MSUBAq
        else if (grp == 2)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_ACC, true, FOP_SUB); // SUBAi
        else
            fop_simd(v, dest, fs, ft, fd, bc, SRC_I, DST_ACC, true, FOP_MSUB); // MSUBAi
        return;
    case 10:
        if (grp == 0)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_ACC, true, FOP_ADD); // ADDA
        else if (grp == 1)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_ACC, true, FOP_MADD); // MADDA
        else if (grp == 2)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_ACC, true, FOP_MUL); // MULA
        return; // grp 3 is not an instruction
    case 11:
        if (grp == 0)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_ACC, true, FOP_SUB); // SUBA
        else if (grp == 1)
            fop_simd(v, dest, fs, ft, fd, bc, SRC_FT, DST_ACC, true, FOP_MSUB); // MSUBA
        else if (grp == 2) {                                                    // OPMULA
            float a[3] = {vin(v->vf[fs][1]), vin(v->vf[fs][2]), vin(v->vf[fs][0])};
            float b[3] = {vin(v->vf[ft][2]), vin(v->vf[ft][0]), vin(v->vf[ft][1])};
            uint32_t mac = 0;
            for (int i = 0; i < 3; ++i)
                v->acc[i] = norm(a[i] * b[i], i, mac);
            flags_after(v, mac);
        }
        return; // grp 3: NOP
    }
}

static inline void do_efu(VU1 *v, uint32_t op11, const uint32_t *fs_ptr, uint32_t fsfs) {
    auto fsf = [&](uint32_t sel) { return vin(fs_ptr[sel & 3]); };
    switch (op11) {
    case 0x73C: {
        float x = fsf(0), y = fsf(1), z = fsf(2);
        v->p = x * x + y * y + z * z;
        return;
    }
    case 0x73D: {
        float x = fsf(0), y = fsf(1), z = fsf(2);
        float s = x * x + y * y + z * z;
        v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF);
        return;
    }
    case 0x73E: {
        float x = fsf(0), y = fsf(1), z = fsf(2);
        v->p = std::sqrt(x * x + y * y + z * z);
        return;
    }
    case 0x73F: {
        float x = fsf(0), y = fsf(1), z = fsf(2);
        float s = std::sqrt(x * x + y * y + z * z);
        v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF);
        return;
    }
    case 0x77C: {
        float x = fsf(0), y = fsf(1);
        v->p = std::atan2(y, x) * 0.0f + std::atan(x == 0 ? 0.0f : y / x);
        return;
    }
    case 0x77D: {
        float x = fsf(0), z = fsf(2);
        v->p = std::atan(x == 0 ? 0.0f : z / x);
        return;
    }
    case 0x77E:
        v->p = fsf(0) + fsf(1) + fsf(2) + fsf(3);
        return;
    case 0x7BC:
        v->p = std::sqrt(std::fabs(fsf(fsfs)));
        return;
    case 0x7BD: {
        float s = std::sqrt(std::fabs(fsf(fsfs)));
        v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF);
        return;
    }
    case 0x7BE: {
        float s = fsf(fsfs);
        v->p = s != 0 ? 1.0f / s : bf(0x7F7FFFFF);
        return;
    }
    case 0x7BF:
        return;
    case 0x7FC:
        v->p = std::sin(fsf(fsfs));
        return;
    case 0x7FD:
        v->p = std::atan(fsf(fsfs));
        return;
    case 0x7FE:
        v->p = std::exp(-fsf(fsfs));
        return;
    default: {
        static int n = 0;
        if (n++ < 10)
            std::fprintf(stderr, "vu1: lower special 0x%03x not served\n", op11);
        return;
    }
    }
}

static inline void lower(Ctx &c, uint32_t code, uint32_t opc, uint32_t op11) {
    VU1 *v = c.v;
    uint32_t dest = (code >> 21) & 0xF;
    uint32_t ft = (code >> 16) & 31, fs = (code >> 11) & 31;
    uint32_t it = ft & 15, is = fs & 15, id = (code >> 6) & 15;
    int32_t imm11 = (int32_t)(code & 0x7FF);
    if (imm11 & 0x400)
        imm11 -= 0x800;
    uint32_t imm15 = (code & 0x7FF) | ((code >> 10) & 0x7800);
    uint32_t imm12 = (code & 0x7FF) | ((code >> 10) & 0x800);
    uint32_t imm24 = code & 0xFFFFFF;
    auto vi_set = [&](uint32_t r, uint32_t val) {
        if (r)
            v->vi[r & 15] = (uint16_t)val;
    };
    auto vi_get = [&](uint32_t r) -> uint32_t { return r ? v->vi[r & 15] : 0; };
    auto mem = [&](uint32_t qa) { return (uint32_t *)(v->data + ((qa & 0x3FF) * 16)); };
    auto snap = [&](uint32_t r, int lane) -> uint32_t { return c.snap_vf[r][lane]; };
    auto fsf = [&](uint32_t reg, uint32_t sel) { return vin(c.snap_vf[reg][sel & 3]); };
    switch (opc) {
    case 0x00: {
        uint32_t *m = mem(vi_get(is) + imm11);
        if (dest == 0xF && ft)
            std::memcpy(v->vf[ft], m, 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i) && ft)
                    v->vf[ft][i] = m[i];
        return;
    } // LQ
    case 0x01: {
        uint32_t *m = mem(vi_get(it) + imm11);
        if (dest == 0xF)
            std::memcpy(m, c.snap_vf[fs], 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i))
                    m[i] = snap(fs, i);
        return;
    } // SQ
    case 0x04: {
        uint32_t *m = mem(vi_get(is) + imm11);
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i))
                vi_set(it, m[i]);
        return;
    } // ILW
    case 0x05: {
        uint32_t *m = mem(vi_get(is) + imm11);
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i))
                m[i] = vi_get(it);
        return;
    } // ISW
    case 0x08:
        vi_set(it, vi_get(is) + imm15);
        return; // IADDIU
    case 0x09:
        vi_set(it, vi_get(is) - imm15);
        return; // ISUBIU
    case 0x10:
        vi_set(1, (c.snap_clip & 0xFFFFFF) == imm24);
        return; // FCEQ
    case 0x11:
        v->clip = imm24;
        return; // FCSET
    case 0x12:
        vi_set(1, (c.snap_clip & imm24) != 0);
        return; // FCAND
    case 0x13:
        vi_set(1, ((c.snap_clip | imm24) & 0xFFFFFF) == 0xFFFFFF);
        return; // FCOR
    case 0x14:
        vi_set(it, (c.snap_status & 0xFFF) == imm12);
        return; // FSEQ
    case 0x15:
        v->status = (v->status & 0x3F) | (imm12 & 0xFC0);
        return; // FSSET
    case 0x16:
        vi_set(it, c.snap_status & imm12);
        return; // FSAND
    case 0x17:
        vi_set(it, c.snap_status | imm12);
        return; // FSOR
    case 0x18:
        vi_set(it, c.snap_mac == vi_get(is));
        return; // FMEQ
    case 0x1A:
        vi_set(it, c.snap_mac & vi_get(is));
        return; // FMAND
    case 0x1B:
        vi_set(it, c.snap_mac | vi_get(is));
        return; // FMOR
    case 0x1C:
        vi_set(it, c.snap_clip & 0xFFF);
        return; // FCGET
    case 0x20:
        c.branch = true;
        c.target = (uint32_t)imm11;
        return; // B (relative, fixed by the caller)
    case 0x21:
        vi_set(it, 0);
        c.branch = true;
        c.target = (uint32_t)imm11;
        return; // BAL (link set by the caller)
    case 0x24:
        c.branch = true;
        c.absolute = true;
        c.target = vi_get(is);
        return; // JR (absolute)
    case 0x25:
        c.branch = true;
        c.absolute = true;
        c.target = vi_get(is);
        return; // JALR
    case 0x28:
        if (vi_get(it) == vi_get(is)) {
            c.branch = true;
            c.target = (uint32_t)imm11;
        }
        return; // IBEQ
    case 0x29:
        if (vi_get(it) != vi_get(is)) {
            c.branch = true;
            c.target = (uint32_t)imm11;
        }
        return; // IBNE
    case 0x2C:
        if ((int16_t)vi_get(is) < 0) {
            c.branch = true;
            c.target = (uint32_t)imm11;
        }
        return; // IBLTZ
    case 0x2D:
        if ((int16_t)vi_get(is) > 0) {
            c.branch = true;
            c.target = (uint32_t)imm11;
        }
        return; // IBGTZ
    case 0x2E:
        if ((int16_t)vi_get(is) <= 0) {
            c.branch = true;
            c.target = (uint32_t)imm11;
        }
        return; // IBLEZ
    case 0x2F:
        if ((int16_t)vi_get(is) >= 0) {
            c.branch = true;
            c.target = (uint32_t)imm11;
        }
        return; // IBGEZ
    case 0x40:
        break;
    default: {
        static int n = 0;
        if (n++ < 10)
            std::fprintf(stderr, "vu1: lower opcode 0x%02x not served (word 0x%08x)\n", opc, code);
        return;
    }
    }
    uint32_t low6 = op11 & 0x3F;
    uint32_t fsfs = (code >> 21) & 3, ftfs = (code >> 23) & 3;
    switch (low6) {
    case 0x30:
        vi_set(id, vi_get(is) + vi_get(it));
        return; // IADD
    case 0x31:
        vi_set(id, vi_get(is) - vi_get(it));
        return; // ISUB
    case 0x32: {
        int32_t k = (code >> 6) & 31;
        if (k & 16)
            k -= 32;
        vi_set(it, vi_get(is) + k);
        return;
    } // IADDI
    case 0x34:
        vi_set(id, vi_get(is) & vi_get(it));
        return; // IAND
    case 0x35:
        vi_set(id, vi_get(is) | vi_get(it));
        return; // IOR
    }
    switch (op11) {
    case 0x33C:
        if (dest == 0xF && ft)
            std::memcpy(v->vf[ft], c.snap_vf[fs], 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i) && ft)
                    v->vf[ft][i] = snap(fs, i);
        return;   // MOVE
    case 0x33D: { // MR32
        uint32_t t[4] = {snap(fs, 1), snap(fs, 2), snap(fs, 3), snap(fs, 0)};
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i) && ft)
                v->vf[ft][i] = t[i];
        return;
    }
    case 0x37C: {
        uint32_t *m = mem(vi_get(is));
        if (dest == 0xF && ft)
            std::memcpy(v->vf[ft], m, 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i) && ft)
                    v->vf[ft][i] = m[i];
        vi_set(is, vi_get(is) + 1);
        return;
    } // LQI
    case 0x37D: {
        uint32_t *m = mem(vi_get(it));
        if (dest == 0xF)
            std::memcpy(m, c.snap_vf[fs], 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i))
                    m[i] = snap(fs, i);
        vi_set(it, vi_get(it) + 1);
        return;
    } // SQI
    case 0x37E: {
        vi_set(is, vi_get(is) - 1);
        uint32_t *m = mem(vi_get(is));
        if (dest == 0xF && ft)
            std::memcpy(v->vf[ft], m, 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i) && ft)
                    v->vf[ft][i] = m[i];
        return;
    } // LQD
    case 0x37F: {
        vi_set(it, vi_get(it) - 1);
        uint32_t *m = mem(vi_get(it));
        if (dest == 0xF)
            std::memcpy(m, c.snap_vf[fs], 16);
        else
            for (int i = 0; i < 4; ++i)
                if (lane_on(dest, i))
                    m[i] = snap(fs, i);
        return;
    } // SQD
    case 0x3BC: { // DIV
        float a = fsf(fs, fsfs), b = fsf(ft, ftfs);
        v->status &= ~0x30u;
        if (b == 0.0f) {
            if (a == 0.0f)
                v->status |= 0x10 | 0x400;
            else
                v->status |= 0x20 | 0x800;
            v->q = bf(((fb(a) ^ fb(b)) & 0x80000000u) | 0x7F7FFFFFu);
        } else {
            v->q = a / b;
            uint32_t m = 0;
            v->q = bf(norm(v->q, 0, m));
        }
        return;
    }
    case 0x3BD: { // SQRT
        float b = fsf(ft, ftfs);
        v->status &= ~0x30u;
        if (b < 0.0f)
            v->status |= 0x10 | 0x400;
        v->q = std::sqrt(std::fabs(b));
        return;
    }
    case 0x3BE: { // RSQRT
        float a = fsf(fs, fsfs), b = fsf(ft, ftfs);
        v->status &= ~0x30u;
        if (b == 0.0f) {
            v->status |= (a == 0.0f ? 0x10 | 0x400 : 0x20 | 0x800);
            v->q = bf(((fb(a) ^ fb(b)) & 0x80000000u) | 0x7F7FFFFFu);
        } else {
            if (b < 0.0f)
                v->status |= 0x10 | 0x400;
            v->q = a / std::sqrt(std::fabs(b));
            uint32_t m = 0;
            v->q = bf(norm(v->q, 0, m));
        }
        return;
    }
    case 0x3BF:
        return; // WAITQ
    case 0x3FC:
        vi_set(it, c.snap_vf[fs][fsfs] & 0xFFFF);
        return; // MTIR
    case 0x3FD:
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i) && ft)
                v->vf[ft][i] = (uint32_t)(int32_t)(int16_t)vi_get(is);
        return; // MFIR
    case 0x3FE: {
        uint32_t *m = mem(vi_get(is));
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i))
                vi_set(it, m[i]);
        return;
    } // ILWR
    case 0x3FF: {
        uint32_t *m = mem(vi_get(is));
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i))
                m[i] = vi_get(it);
        return;
    } // ISWR
    case 0x43C: { // RNEXT
        uint32_t x = ((v->r >> 4) ^ (v->r >> 22)) & 1;
        v->r = 0x3F800000u | (((v->r << 1) | x) & 0x7FFFFF);
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i) && ft)
                v->vf[ft][i] = v->r;
        return;
    }
    case 0x43D:
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i) && ft)
                v->vf[ft][i] = v->r;
        return; // RGET
    case 0x43E:
        v->r = 0x3F800000u | (c.snap_vf[fs][fsfs] & 0x7FFFFF);
        return; // RINIT
    case 0x43F:
        v->r = 0x3F800000u | ((v->r ^ c.snap_vf[fs][fsfs]) & 0x7FFFFF);
        return; // RXOR
    case 0x67C:
        for (int i = 0; i < 4; ++i)
            if (lane_on(dest, i) && ft)
                v->vf[ft][i] = fb(v->p);
        return; // MFP
    case 0x6BC:
        vi_set(it, (uint32_t)v->top);
        return; // XTOP
    case 0x6BD:
        vi_set(it, (uint32_t)v->itop);
        return; // XITOP
    case 0x6FC:
        ++v->kicks;
        vu1_xgkick(v->data, vi_get(is));
        return; // XGKICK
    default:
        do_efu(v, op11, c.snap_vf[fs], fsfs);
        return;
    }
    (void)ftfs;
}

template <bool Static, uint32_t Lo = 0, uint32_t Hi = 0, uint32_t Upper = 0, uint32_t Form = 0,
          uint32_t Lower = 0, uint32_t Special = 0>
static inline void pair(Ctx &c, uint32_t pc) {
    (void)pc;
    VU1 *v = c.v;
    const auto lo = Lo, hi = Hi;
    if constexpr (!(Hi & 0x80000000u) && (Lower == 1 || Lower == 0x40)) {
        constexpr uint32_t fs = (Lo >> 11) & 31, ft = (Lo >> 16) & 31;
        std::memcpy(c.snap_vf[fs], v->vf[fs], sizeof v->vf[fs]);
        if constexpr (ft != fs && Lower == 0x40)
            std::memcpy(c.snap_vf[ft], v->vf[ft], sizeof v->vf[ft]);
    }
    c.snap_mac = v->mac;
    c.snap_status = v->status;
    c.snap_clip = v->clip;
    c.branch = false;
    c.absolute = false;
    c.lower_word = lo;
    c.upper_word = hi;
    if constexpr (Hi & 0x80000000u)
        v->i_reg = vin(lo);
    upper(c, hi, Upper, Form);
    if constexpr (!(Hi & 0x80000000u) && Lo != 0x8000033cu)
        lower(c, lo, Lower, Special);
}

#ifdef TS_VU1_GENERATED
#include TS_VU1_GENERATED
#else
const std::span<const VU1CompiledProgram> vu1_compiled_programs{};
#endif

namespace {
enum UOp : uint8_t {
    U_NOP = 0,
    // Flat FMAC ops (1..20): all write MAC/status flags (is_fmac = u_op <= U_MSUB_Q).
    U_ADD_FT,
    U_ADD_BC,
    U_ADD_I,
    U_ADD_Q,
    U_SUB_FT,
    U_SUB_BC,
    U_SUB_I,
    U_SUB_Q,
    U_MUL_FT,
    U_MUL_BC,
    U_MUL_I,
    U_MUL_Q,
    U_MADD_FT,
    U_MADD_BC,
    U_MADD_I,
    U_MADD_Q,
    U_MSUB_FT,
    U_MSUB_BC,
    U_MSUB_I,
    U_MSUB_Q,
    // Flat MAX/MIN ops (21..26): do not write MAC/status flags.
    U_MAX_FT,
    U_MAX_BC,
    U_MAX_I,
    U_MIN_FT,
    U_MIN_BC,
    U_MIN_I,
    // Special upper ops (27..32).
    U_OPMSUB,
    U_OPMULA,
    U_ITOF,
    U_FTOI,
    U_ABS,
    U_CLIP,
};

enum LOp : uint8_t {
    L_NOP = 0,
    L_LQ,
    L_SQ,
    L_ILW,
    L_ISW,
    L_IADDIU,
    L_ISUBIU,
    L_FCEQ,
    L_FCSET,
    L_FCAND,
    L_FCOR,
    L_FSEQ,
    L_FSSET,
    L_FSAND,
    L_FSOR,
    L_FMEQ,
    L_FMAND,
    L_FMOR,
    L_FCGET,
    L_B,
    L_BAL,
    L_JR,
    L_JALR,
    L_IBEQ,
    L_IBNE,
    L_IBLTZ,
    L_IBGTZ,
    L_IBLEZ,
    L_IBGEZ,
    L_IADD,
    L_ISUB,
    L_IADDI,
    L_IAND,
    L_IOR,
    L_MOVE,
    L_MR32,
    L_LQI,
    L_SQI,
    L_LQD,
    L_SQD,
    L_DIV,
    L_SQRT,
    L_RSQRT,
    L_MTIR,
    L_MFIR,
    L_ILWR,
    L_ISWR,
    L_RNEXT,
    L_RGET,
    L_RINIT,
    L_RXOR,
    L_MFP,
    L_XTOP,
    L_XITOP,
    L_XGKICK,
    L_EFU,
    L_UNKNOWN_OPC,
};

enum PairFlags : uint8_t {
    PF_IBIT = 1u << 0,
    PF_EBIT = 1u << 1,
    PF_U_ACC = 1u << 2,
    PF_SNAP_VF = 1u << 3,
    PF_SNAP_FLAGS = 1u << 4,
    PF_BRANCH = 1u << 5,
    PF_SNAP_FS = 1u << 6,
    PF_SNAP_FT = 1u << 7,
};

// Compact 16-byte pre-decoded VU1 instruction pair (4 pairs per 64B cache line).
struct alignas(16) DecodedPair {
    uint8_t u_op;
    uint8_t u_dest;
    uint8_t u_fs;
    uint8_t u_ft;
    uint8_t u_fd;
    uint8_t u_bc;
    uint8_t l_op;
    uint8_t l_dest;
    uint8_t l_fs;
    uint8_t l_ft;
    uint8_t l_id;
    uint8_t pflags;
    int16_t l_imm11;
    uint16_t l_imm15;
};
static_assert(sizeof(DecodedPair) == 16);

DecodedPair g_decode_cache[2048]{};
uint64_t g_decode_raw[2048]{};
uint8_t g_decode_valid[2048]{};
#ifndef VU1_NO_SHIM
DecodedPair g_trusted_cache[2048]{};
#endif

void decode_pair_into(DecodedPair &p, uint64_t raw) {
    const uint32_t lo = static_cast<uint32_t>(raw);
    const uint32_t hi = static_cast<uint32_t>(raw >> 32);
    p = {};
    p.u_dest = (hi >> 21) & 0xFu;
    p.u_ft = (hi >> 16) & 31u;
    p.u_fs = (hi >> 11) & 31u;
    p.u_fd = (hi >> 6) & 31u;
    p.u_bc = hi & 3u;
    if (hi & 0x80000000u)
        p.pflags |= PF_IBIT;
    if (hi & 0x40000000u)
        p.pflags |= PF_EBIT;

    uint8_t u_wreg = 0;
    const uint32_t op = hi & 0x3Fu;
    const uint32_t form = (hi >> 6) & 31u;
    if (op < 0x3Cu) {
        if (op < 0x1Cu) {
            static constexpr uint8_t kBcOps[7] = {
                U_ADD_BC, U_SUB_BC, U_MADD_BC, U_MSUB_BC, U_MAX_BC, U_MIN_BC, U_MUL_BC,
            };
            p.u_op = kBcOps[op >> 2];
            u_wreg = p.u_fd;
        } else {
            switch (op) {
            case 0x1C:
                p.u_op = U_MUL_Q;
                u_wreg = p.u_fd;
                break;
            case 0x1D:
                p.u_op = U_MAX_I;
                u_wreg = p.u_fd;
                break;
            case 0x1E:
                p.u_op = U_MUL_I;
                u_wreg = p.u_fd;
                break;
            case 0x1F:
                p.u_op = U_MIN_I;
                u_wreg = p.u_fd;
                break;
            case 0x20:
                p.u_op = U_ADD_Q;
                u_wreg = p.u_fd;
                break;
            case 0x21:
                p.u_op = U_MADD_Q;
                u_wreg = p.u_fd;
                break;
            case 0x22:
                p.u_op = U_ADD_I;
                u_wreg = p.u_fd;
                break;
            case 0x23:
                p.u_op = U_MADD_I;
                u_wreg = p.u_fd;
                break;
            case 0x24:
                p.u_op = U_SUB_Q;
                u_wreg = p.u_fd;
                break;
            case 0x25:
                p.u_op = U_MSUB_Q;
                u_wreg = p.u_fd;
                break;
            case 0x26:
                p.u_op = U_SUB_I;
                u_wreg = p.u_fd;
                break;
            case 0x27:
                p.u_op = U_MSUB_I;
                u_wreg = p.u_fd;
                break;
            case 0x28:
                p.u_op = U_ADD_FT;
                u_wreg = p.u_fd;
                break;
            case 0x29:
                p.u_op = U_MADD_FT;
                u_wreg = p.u_fd;
                break;
            case 0x2A:
                p.u_op = U_MUL_FT;
                u_wreg = p.u_fd;
                break;
            case 0x2B:
                p.u_op = U_MAX_FT;
                u_wreg = p.u_fd;
                break;
            case 0x2C:
                p.u_op = U_SUB_FT;
                u_wreg = p.u_fd;
                break;
            case 0x2D:
                p.u_op = U_MSUB_FT;
                u_wreg = p.u_fd;
                break;
            case 0x2E:
                p.u_op = U_OPMSUB;
                u_wreg = p.u_fd;
                break;
            case 0x2F:
                p.u_op = U_MIN_FT;
                u_wreg = p.u_fd;
                break;
            default:
                p.u_op = U_NOP;
                break;
            }
        }
    } else {
        const uint32_t grp = op & 3u;
        switch (form) {
        case 0:
            p.u_op = U_ADD_BC;
            p.pflags |= PF_U_ACC;
            break;
        case 1:
            p.u_op = U_SUB_BC;
            p.pflags |= PF_U_ACC;
            break;
        case 2:
            p.u_op = U_MADD_BC;
            p.pflags |= PF_U_ACC;
            break;
        case 3:
            p.u_op = U_MSUB_BC;
            p.pflags |= PF_U_ACC;
            break;
        case 4:
            p.u_op = U_ITOF;
            u_wreg = p.u_ft;
            break;
        case 5:
            p.u_op = U_FTOI;
            u_wreg = p.u_ft;
            break;
        case 6:
            p.u_op = U_MUL_BC;
            p.pflags |= PF_U_ACC;
            break;
        case 7:
            if (grp == 0) {
                p.u_op = U_MUL_Q;
                p.pflags |= PF_U_ACC;
            } else if (grp == 1) {
                p.u_op = U_ABS;
                u_wreg = p.u_ft;
            } else if (grp == 2) {
                p.u_op = U_MUL_I;
                p.pflags |= PF_U_ACC;
            } else
                p.u_op = U_CLIP;
            break;
        case 8:
            if (grp == 0)
                p.u_op = U_ADD_Q;
            else if (grp == 1)
                p.u_op = U_MADD_Q;
            else if (grp == 2)
                p.u_op = U_ADD_I;
            else
                p.u_op = U_MADD_I;
            p.pflags |= PF_U_ACC;
            break;
        case 9:
            if (grp == 0)
                p.u_op = U_SUB_Q;
            else if (grp == 1)
                p.u_op = U_MSUB_Q;
            else if (grp == 2)
                p.u_op = U_SUB_I;
            else
                p.u_op = U_MSUB_I;
            p.pflags |= PF_U_ACC;
            break;
        case 10:
            if (grp == 0) {
                p.u_op = U_ADD_FT;
                p.pflags |= PF_U_ACC;
            } else if (grp == 1) {
                p.u_op = U_MADD_FT;
                p.pflags |= PF_U_ACC;
            } else if (grp == 2) {
                p.u_op = U_MUL_FT;
                p.pflags |= PF_U_ACC;
            }
            break;
        case 11:
            if (grp == 0) {
                p.u_op = U_SUB_FT;
                p.pflags |= PF_U_ACC;
            } else if (grp == 1) {
                p.u_op = U_MSUB_FT;
                p.pflags |= PF_U_ACC;
            } else if (grp == 2) {
                p.u_op = U_OPMULA;
            }
            break;
        }
    }

    if ((hi & 0x80000000u) || lo == 0x8000033Cu) {
        p.l_op = L_NOP;
        return;
    }

    p.l_dest = (lo >> 21) & 0xFu;
    p.l_ft = (lo >> 16) & 31u;
    p.l_fs = (lo >> 11) & 31u;
    p.l_id = (lo >> 6) & 15u;
    int32_t imm11 = static_cast<int32_t>(lo & 0x7FFu);
    if (imm11 & 0x400)
        imm11 -= 0x800;
    p.l_imm11 = static_cast<int16_t>(imm11);
    p.l_imm15 = static_cast<uint16_t>((lo & 0x7FFu) | ((lo >> 10) & 0x7800u));

    bool reads_fs = false, reads_ft = false;
    const uint32_t opc = lo >> 25;
    switch (opc) {
    case 0x00:
        p.l_op = L_LQ;
        break;
    case 0x01:
        p.l_op = L_SQ;
        reads_fs = true;
        break;
    case 0x04:
        p.l_op = L_ILW;
        break;
    case 0x05:
        p.l_op = L_ISW;
        break;
    case 0x08:
        p.l_op = L_IADDIU;
        break;
    case 0x09:
        p.l_op = L_ISUBIU;
        break;
    case 0x10:
        p.l_op = L_FCEQ;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x11:
        p.l_op = L_FCSET;
        break;
    case 0x12:
        p.l_op = L_FCAND;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x13:
        p.l_op = L_FCOR;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x14:
        p.l_op = L_FSEQ;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x15:
        p.l_op = L_FSSET;
        break;
    case 0x16:
        p.l_op = L_FSAND;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x17:
        p.l_op = L_FSOR;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x18:
        p.l_op = L_FMEQ;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x1A:
        p.l_op = L_FMAND;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x1B:
        p.l_op = L_FMOR;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x1C:
        p.l_op = L_FCGET;
        p.pflags |= PF_SNAP_FLAGS;
        break;
    case 0x20:
        p.l_op = L_B;
        p.pflags |= PF_BRANCH;
        break;
    case 0x21:
        p.l_op = L_BAL;
        p.pflags |= PF_BRANCH;
        break;
    case 0x24:
        p.l_op = L_JR;
        p.pflags |= PF_BRANCH;
        break;
    case 0x25:
        p.l_op = L_JALR;
        p.pflags |= PF_BRANCH;
        break;
    case 0x28:
        p.l_op = L_IBEQ;
        p.pflags |= PF_BRANCH;
        break;
    case 0x29:
        p.l_op = L_IBNE;
        p.pflags |= PF_BRANCH;
        break;
    case 0x2C:
        p.l_op = L_IBLTZ;
        p.pflags |= PF_BRANCH;
        break;
    case 0x2D:
        p.l_op = L_IBGTZ;
        p.pflags |= PF_BRANCH;
        break;
    case 0x2E:
        p.l_op = L_IBLEZ;
        p.pflags |= PF_BRANCH;
        break;
    case 0x2F:
        p.l_op = L_IBGEZ;
        p.pflags |= PF_BRANCH;
        break;
    case 0x40: {
        const uint32_t op11 = lo & 0x7FFu;
        const uint32_t low6 = op11 & 0x3Fu;
        if (low6 == 0x30) {
            p.l_op = L_IADD;
            break;
        }
        if (low6 == 0x31) {
            p.l_op = L_ISUB;
            break;
        }
        if (low6 == 0x32) {
            int32_t k = static_cast<int32_t>((lo >> 6) & 31u);
            if (k & 16)
                k -= 32;
            p.l_imm11 = static_cast<int16_t>(k);
            p.l_op = L_IADDI;
            break;
        }
        if (low6 == 0x34) {
            p.l_op = L_IAND;
            break;
        }
        if (low6 == 0x35) {
            p.l_op = L_IOR;
            break;
        }
        switch (op11) {
        case 0x33C:
            p.l_op = L_MOVE;
            reads_fs = true;
            break;
        case 0x33D:
            p.l_op = L_MR32;
            reads_fs = true;
            break;
        case 0x37C:
            p.l_op = L_LQI;
            break;
        case 0x37D:
            p.l_op = L_SQI;
            reads_fs = true;
            break;
        case 0x37E:
            p.l_op = L_LQD;
            break;
        case 0x37F:
            p.l_op = L_SQD;
            reads_fs = true;
            break;
        case 0x3BC:
            p.l_op = L_DIV;
            reads_fs = true;
            reads_ft = true;
            break;
        case 0x3BD:
            p.l_op = L_SQRT;
            reads_ft = true;
            break;
        case 0x3BE:
            p.l_op = L_RSQRT;
            reads_fs = true;
            reads_ft = true;
            break;
        case 0x3BF:
            p.l_op = L_NOP;
            break;
        case 0x3FC:
            p.l_op = L_MTIR;
            reads_fs = true;
            break;
        case 0x3FD:
            p.l_op = L_MFIR;
            break;
        case 0x3FE:
            p.l_op = L_ILWR;
            break;
        case 0x3FF:
            p.l_op = L_ISWR;
            break;
        case 0x43C:
            p.l_op = L_RNEXT;
            break;
        case 0x43D:
            p.l_op = L_RGET;
            break;
        case 0x43E:
            p.l_op = L_RINIT;
            reads_fs = true;
            break;
        case 0x43F:
            p.l_op = L_RXOR;
            reads_fs = true;
            break;
        case 0x67C:
            p.l_op = L_MFP;
            break;
        case 0x6BC:
            p.l_op = L_XTOP;
            break;
        case 0x6BD:
            p.l_op = L_XITOP;
            break;
        case 0x6FC:
            p.l_op = L_XGKICK;
            break;
        case 0x7BF:
            p.l_op = L_NOP;
            break;
        default:
            p.l_op = L_EFU;
            reads_fs = true;
            break;
        }
        break;
    }
    default:
        p.l_op = L_UNKNOWN_OPC;
        break;
    }

    if (u_wreg != 0) {
        if (reads_fs && p.l_fs == u_wreg)
            p.pflags |= PF_SNAP_VF | PF_SNAP_FS;
        if (reads_ft && p.l_ft == u_wreg)
            p.pflags |= PF_SNAP_VF | PF_SNAP_FT;
    }
}

template <bool TrustedMicro> static void execute_interp(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    v->hit_limit = false;
    if (max_pairs == 0) {
        v->hit_limit = true;
        v->tpc = pc;
        return;
    }
    v->vf[0][0] = v->vf[0][1] = v->vf[0][2] = 0;
    v->vf[0][3] = 0x3F800000u;
    v->vi[0] = 0;

    bool pending = false;
    uint32_t pend_tgt = 0;
    int end_in = -1;

    // Track registers guaranteed to hold zero denormal lanes so repeated reads skip vin4().
    uint32_t vf_clean = 1u;
    uint32_t acc_clean = 0u;
    // Defer fast-path FMAC MAC/status updates once sticky Z+S bits are already latched.
    bool sticky_zs = (v->status & 0xC0u) == 0xC0u;
    bool flags_pending = false;
    __m128 pending_vres = _mm_setzero_ps();
    uint32_t pending_dest = 0;

    auto flush_flags = [&]() {
        const __m128i bi = _mm_castps_si128(pending_vres);
        const __m128i abs_b = _mm_and_si128(bi, _mm_set1_epi32(0x7FFFFFFF));
        const __m128i is_zero = _mm_cmpeq_epi32(abs_b, _mm_setzero_si128());
        const uint32_t z_bits = kRev4[_mm_movemask_ps(_mm_castsi128_ps(is_zero))] & pending_dest;
        const uint32_t s_bits = kRev4[_mm_movemask_ps(pending_vres)] & pending_dest;
        v->mac = z_bits | (s_bits << 4);
        const uint32_t inst = (z_bits ? 1u : 0u) | (s_bits ? 2u : 0u);
        v->status = (v->status & 0xFC0u) | inst | (inst << 6);
        flags_pending = false;
    };
    auto load_vf = [&](uint32_t r) -> __m128 {
        const uint32_t bit = 1u << r;
        if (__builtin_expect((vf_clean & bit) != 0, 1))
            return _mm_load_ps(reinterpret_cast<const float *>(v->vf[r]));
        return vin4_clean_or_mark(v->vf[r], vf_clean, bit);
    };
    auto load_acc = [&]() -> __m128 {
        if (__builtin_expect(acc_clean != 0, 1))
            return _mm_load_ps(reinterpret_cast<const float *>(v->acc));
        return vin4_clean_or_mark(v->acc, acc_clean, 1u);
    };
    auto load_lo = [&](uint32_t at) -> uint32_t {
        uint32_t lo;
        std::memcpy(&lo, v->micro + at * 8, 4);
        return lo;
    };
    auto vi_set = [&](uint32_t r, uint32_t val) {
        if (r)
            v->vi[r] = static_cast<uint16_t>(val);
    };
    auto vi_get = [&](uint32_t r) -> uint32_t { return v->vi[r]; };
    auto mem = [&](uint32_t qa) {
        return reinterpret_cast<uint32_t *>(v->data + ((qa & 0x3FFu) << 4));
    };

    for (uint64_t n = 0; n < max_pairs; ++n) {
        pc &= 0x7FFu;
        const DecodedPair *pp;
#ifndef VU1_NO_SHIM
        if constexpr (TrustedMicro) {
            pp = &g_trusted_cache[pc];
        } else
#endif
        {
            uint64_t raw;
            std::memcpy(&raw, v->micro + pc * 8, 8);
            if (__builtin_expect(!g_decode_valid[pc] || g_decode_raw[pc] != raw, 0)) {
                decode_pair_into(g_decode_cache[pc], raw);
                g_decode_raw[pc] = raw;
                g_decode_valid[pc] = 1;
            }
            pp = &g_decode_cache[pc];
        }
        const DecodedPair &p = *pp;

        const uint8_t pf = p.pflags;
        alignas(16) uint32_t saved_vf[4];
        if (__builtin_expect(pf & PF_SNAP_VF, 0)) {
            const uint32_t snap_reg = (pf & PF_SNAP_FS) ? p.l_fs : p.l_ft;
            _mm_store_si128(reinterpret_cast<__m128i *>(saved_vf),
                            _mm_load_si128(reinterpret_cast<const __m128i *>(v->vf[snap_reg])));
        }
        uint32_t snap_mac = 0, snap_status = 0, snap_clip = 0;
        if (__builtin_expect(pf & PF_SNAP_FLAGS, 0)) {
            if (flags_pending)
                flush_flags();
            snap_mac = v->mac;
            snap_status = v->status;
            snap_clip = v->clip;
        }
        if (__builtin_expect(pf & PF_IBIT, 0))
            v->i_reg = vin(load_lo(pc));

        // ---- Upper half ----
        const uint8_t u_op = p.u_op;
        if (u_op) {
            if (__builtin_expect(u_op <= U_MIN_I, 1)) {
                const __m128 va = load_vf(p.u_fs);
                auto load_bc = [&]() -> __m128 {
                    const uint32_t b = v->vf[p.u_ft][p.u_bc];
                    return _mm_set1_ps((vf_clean & (1u << p.u_ft)) ? bf(b) : vin(b));
                };
                __m128 vres;
                switch (u_op) {
                case U_ADD_FT:
                    vres = _mm_add_ps(va, load_vf(p.u_ft));
                    break;
                case U_ADD_BC:
                    vres = _mm_add_ps(va, load_bc());
                    break;
                case U_ADD_I:
                    vres = _mm_add_ps(va, _mm_set1_ps(v->i_reg));
                    break;
                case U_ADD_Q:
                    vres = _mm_add_ps(va, _mm_set1_ps(v->q));
                    break;
                case U_SUB_FT:
                    vres = _mm_sub_ps(va, load_vf(p.u_ft));
                    break;
                case U_SUB_BC:
                    vres = _mm_sub_ps(va, load_bc());
                    break;
                case U_SUB_I:
                    vres = _mm_sub_ps(va, _mm_set1_ps(v->i_reg));
                    break;
                case U_SUB_Q:
                    vres = _mm_sub_ps(va, _mm_set1_ps(v->q));
                    break;
                case U_MUL_FT:
                    vres = _mm_mul_ps(va, load_vf(p.u_ft));
                    break;
                case U_MUL_BC:
                    vres = _mm_mul_ps(va, load_bc());
                    break;
                case U_MUL_I:
                    vres = _mm_mul_ps(va, _mm_set1_ps(v->i_reg));
                    break;
                case U_MUL_Q:
                    vres = _mm_mul_ps(va, _mm_set1_ps(v->q));
                    break;
                case U_MADD_FT:
                    vres = _mm_add_ps(load_acc(), _mm_mul_ps(va, load_vf(p.u_ft)));
                    break;
                case U_MADD_BC:
                    vres = _mm_add_ps(load_acc(), _mm_mul_ps(va, load_bc()));
                    break;
                case U_MADD_I:
                    vres = _mm_add_ps(load_acc(), _mm_mul_ps(va, _mm_set1_ps(v->i_reg)));
                    break;
                case U_MADD_Q:
                    vres = _mm_add_ps(load_acc(), _mm_mul_ps(va, _mm_set1_ps(v->q)));
                    break;
                case U_MSUB_FT:
                    vres = _mm_sub_ps(load_acc(), _mm_mul_ps(va, load_vf(p.u_ft)));
                    break;
                case U_MSUB_BC:
                    vres = _mm_sub_ps(load_acc(), _mm_mul_ps(va, load_bc()));
                    break;
                case U_MSUB_I:
                    vres = _mm_sub_ps(load_acc(), _mm_mul_ps(va, _mm_set1_ps(v->i_reg)));
                    break;
                case U_MSUB_Q:
                    vres = _mm_sub_ps(load_acc(), _mm_mul_ps(va, _mm_set1_ps(v->q)));
                    break;
                case U_MAX_FT: {
                    const __m128 vb = load_vf(p.u_ft);
                    vres = _mm_blendv_ps(vb, va, _mm_cmpgt_ps(va, vb));
                    break;
                }
                case U_MAX_BC: {
                    const __m128 vb = load_bc();
                    vres = _mm_blendv_ps(vb, va, _mm_cmpgt_ps(va, vb));
                    break;
                }
                case U_MAX_I: {
                    const __m128 vb = _mm_set1_ps(v->i_reg);
                    vres = _mm_blendv_ps(vb, va, _mm_cmpgt_ps(va, vb));
                    break;
                }
                case U_MIN_FT: {
                    const __m128 vb = load_vf(p.u_ft);
                    vres = _mm_blendv_ps(vb, va, _mm_cmplt_ps(va, vb));
                    break;
                }
                case U_MIN_BC: {
                    const __m128 vb = load_bc();
                    vres = _mm_blendv_ps(vb, va, _mm_cmplt_ps(va, vb));
                    break;
                }
                default: {
                    const __m128 vb = _mm_set1_ps(v->i_reg);
                    vres = _mm_blendv_ps(vb, va, _mm_cmplt_ps(va, vb));
                    break;
                }
                }
                const bool to_acc = (pf & PF_U_ACC) != 0;
                uint32_t *d = to_acc ? v->acc : v->vf[p.u_fd];
                const bool write_dst = to_acc || (p.u_fd != 0);
                const bool is_fmac = (u_op <= U_MSUB_Q);
                if (__builtin_expect(is_fmac && sticky_zs, 1)) {
                    if (__builtin_expect(norm4_store_noflags(vres, p.u_dest, d, write_dst), 1)) {
                        pending_vres = vres;
                        pending_dest = p.u_dest;
                        flags_pending = true;
                    } else {
                        norm4_store_slow(v, vres, p.u_dest, d, write_dst, true);
                        flags_pending = false;
                    }
                } else {
                    norm4_store(v, vres, p.u_dest, d, write_dst, is_fmac);
                    if (is_fmac) {
                        flags_pending = false;
                        sticky_zs = (v->status & 0xC0u) == 0xC0u;
                    }
                }
                if (p.u_dest == 0xFu) {
                    if (to_acc)
                        acc_clean = 1u;
                    else if (p.u_fd)
                        vf_clean |= (1u << p.u_fd);
                }
            } else {
                switch (u_op) {
                case U_OPMSUB: {
                    float a[3] = {vin(v->vf[p.u_fs][1]), vin(v->vf[p.u_fs][2]),
                                  vin(v->vf[p.u_fs][0])};
                    float b[3] = {vin(v->vf[p.u_ft][2]), vin(v->vf[p.u_ft][0]),
                                  vin(v->vf[p.u_ft][1])};
                    uint32_t mac = 0, out[3];
                    for (int i = 0; i < 3; ++i)
                        out[i] = norm(vin(v->acc[i]) - a[i] * b[i], i, mac);
                    if (p.u_fd)
                        for (int i = 0; i < 3; ++i)
                            v->vf[p.u_fd][i] = out[i];
                    flags_after(v, mac);
                    flags_pending = false;
                    sticky_zs = (v->status & 0xC0u) == 0xC0u;
                    break;
                }
                case U_OPMULA: {
                    float a[3] = {vin(v->vf[p.u_fs][1]), vin(v->vf[p.u_fs][2]),
                                  vin(v->vf[p.u_fs][0])};
                    float b[3] = {vin(v->vf[p.u_ft][2]), vin(v->vf[p.u_ft][0]),
                                  vin(v->vf[p.u_ft][1])};
                    uint32_t mac = 0;
                    for (int i = 0; i < 3; ++i)
                        v->acc[i] = norm(a[i] * b[i], i, mac);
                    flags_after(v, mac);
                    flags_pending = false;
                    sticky_zs = (v->status & 0xC0u) == 0xC0u;
                    break;
                }
                case U_ITOF:
                    do_itof(v, p.u_dest, p.u_fs, p.u_ft, p.u_bc);
                    if (p.u_ft && p.u_dest == 0xFu)
                        vf_clean |= (1u << p.u_ft);
                    break;
                case U_FTOI:
                    if (p.u_ft && p.u_dest) {
                        do_ftoi_v(v, p.u_dest, p.u_fs, p.u_ft, p.u_bc, load_vf(p.u_fs));
                        vf_clean &= ~(1u << p.u_ft);
                    }
                    break;
                case U_ABS:
                    if (p.u_ft && p.u_dest) {
                        for (int i = 0; i < 4; ++i)
                            if (lane_on(p.u_dest, i))
                                v->vf[p.u_ft][i] = v->vf[p.u_fs][i] & 0x7FFFFFFFu;
                        if (vf_clean & (1u << p.u_fs)) {
                            if (p.u_dest == 0xFu)
                                vf_clean |= (1u << p.u_ft);
                        } else {
                            vf_clean &= ~(1u << p.u_ft);
                        }
                    }
                    break;
                case U_CLIP:
                    do_clip_clean(v, p.u_fs, p.u_ft, vf_clean);
                    break;
                default:
                    break;
                }
            }
        }

        // ---- Lower half ----
        bool branch = false, absolute = false;
        uint32_t target = 0;
        if (p.l_op) {
            const uint32_t dest = p.l_dest;
            const uint32_t fs = p.l_fs, ft = p.l_ft;
            const uint32_t is = fs & 15u, it = ft & 15u;
            const uint32_t *fs_ptr = (pf & PF_SNAP_FS) ? saved_vf : v->vf[fs];
            const uint32_t *ft_ptr = (pf & PF_SNAP_FT) ? saved_vf : v->vf[ft];
            switch (p.l_op) {
            case L_LQ: {
                uint32_t *m = mem(vi_get(is) + p.l_imm11);
                if (ft && dest) {
                    if (dest == 0xFu)
                        std::memcpy(v->vf[ft], m, 16);
                    else
                        for (int i = 0; i < 4; ++i)
                            if (lane_on(dest, i))
                                v->vf[ft][i] = m[i];
                    vf_clean &= ~(1u << ft);
                }
                break;
            }
            case L_SQ: {
                uint32_t *m = mem(vi_get(it) + p.l_imm11);
                if (dest == 0xFu)
                    std::memcpy(m, fs_ptr, 16);
                else
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            m[i] = fs_ptr[i];
                break;
            }
            case L_LQI: {
                uint32_t *m = mem(vi_get(is));
                if (ft && dest) {
                    if (dest == 0xFu)
                        std::memcpy(v->vf[ft], m, 16);
                    else
                        for (int i = 0; i < 4; ++i)
                            if (lane_on(dest, i))
                                v->vf[ft][i] = m[i];
                    vf_clean &= ~(1u << ft);
                }
                vi_set(is, vi_get(is) + 1);
                break;
            }
            case L_SQI: {
                uint32_t *m = mem(vi_get(it));
                if (dest == 0xFu)
                    std::memcpy(m, fs_ptr, 16);
                else
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            m[i] = fs_ptr[i];
                vi_set(it, vi_get(it) + 1);
                break;
            }
            case L_LQD: {
                vi_set(is, vi_get(is) - 1);
                uint32_t *m = mem(vi_get(is));
                if (ft && dest) {
                    if (dest == 0xFu)
                        std::memcpy(v->vf[ft], m, 16);
                    else
                        for (int i = 0; i < 4; ++i)
                            if (lane_on(dest, i))
                                v->vf[ft][i] = m[i];
                    vf_clean &= ~(1u << ft);
                }
                break;
            }
            case L_SQD: {
                vi_set(it, vi_get(it) - 1);
                uint32_t *m = mem(vi_get(it));
                if (dest == 0xFu)
                    std::memcpy(m, fs_ptr, 16);
                else
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            m[i] = fs_ptr[i];
                break;
            }
            case L_MOVE:
                if (ft && dest) {
                    if (dest == 0xFu)
                        std::memcpy(v->vf[ft], fs_ptr, 16);
                    else
                        for (int i = 0; i < 4; ++i)
                            if (lane_on(dest, i))
                                v->vf[ft][i] = fs_ptr[i];
                    if (!(pf & PF_SNAP_FS) && (vf_clean & (1u << fs))) {
                        if (dest == 0xFu)
                            vf_clean |= (1u << ft);
                    } else {
                        vf_clean &= ~(1u << ft);
                    }
                }
                break;
            case L_MR32:
                if (ft && dest) {
                    uint32_t t[4] = {fs_ptr[1], fs_ptr[2], fs_ptr[3], fs_ptr[0]};
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            v->vf[ft][i] = t[i];
                    if (!(pf & PF_SNAP_FS) && (vf_clean & (1u << fs))) {
                        if (dest == 0xFu)
                            vf_clean |= (1u << ft);
                    } else {
                        vf_clean &= ~(1u << ft);
                    }
                }
                break;
            case L_IADDIU:
                vi_set(it, vi_get(is) + p.l_imm15);
                break;
            case L_ISUBIU:
                vi_set(it, vi_get(is) - p.l_imm15);
                break;
            case L_IADD:
                vi_set(p.l_id, vi_get(is) + vi_get(it));
                break;
            case L_ISUB:
                vi_set(p.l_id, vi_get(is) - vi_get(it));
                break;
            case L_IADDI:
                vi_set(it, vi_get(is) + p.l_imm11);
                break;
            case L_IAND:
                vi_set(p.l_id, vi_get(is) & vi_get(it));
                break;
            case L_IOR:
                vi_set(p.l_id, vi_get(is) | vi_get(it));
                break;
            case L_ILW: {
                uint32_t *m = mem(vi_get(is) + p.l_imm11);
                for (int i = 0; i < 4; ++i)
                    if (lane_on(dest, i))
                        vi_set(it, m[i]);
                break;
            }
            case L_ISW: {
                uint32_t *m = mem(vi_get(is) + p.l_imm11);
                for (int i = 0; i < 4; ++i)
                    if (lane_on(dest, i))
                        m[i] = vi_get(it);
                break;
            }
            case L_ILWR: {
                uint32_t *m = mem(vi_get(is));
                for (int i = 0; i < 4; ++i)
                    if (lane_on(dest, i))
                        vi_set(it, m[i]);
                break;
            }
            case L_ISWR: {
                uint32_t *m = mem(vi_get(is));
                for (int i = 0; i < 4; ++i)
                    if (lane_on(dest, i))
                        m[i] = vi_get(it);
                break;
            }
            case L_MTIR:
                vi_set(it, fs_ptr[dest & 3u] & 0xFFFFu);
                break;
            case L_MFIR:
                if (ft && dest) {
                    const uint32_t val = static_cast<uint32_t>(
                        static_cast<int32_t>(static_cast<int16_t>(vi_get(is))));
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            v->vf[ft][i] = val;
                    vf_clean &= ~(1u << ft);
                }
                break;
            case L_B:
                branch = true;
                target = static_cast<uint32_t>(p.l_imm11);
                break;
            case L_BAL:
                vi_set(it, 0);
                branch = true;
                target = static_cast<uint32_t>(p.l_imm11);
                break;
            case L_JR:
                branch = true;
                absolute = true;
                target = vi_get(is);
                break;
            case L_JALR:
                branch = true;
                absolute = true;
                target = vi_get(is);
                break;
            case L_IBEQ:
                if (vi_get(it) == vi_get(is)) {
                    branch = true;
                    target = static_cast<uint32_t>(p.l_imm11);
                }
                break;
            case L_IBNE:
                if (vi_get(it) != vi_get(is)) {
                    branch = true;
                    target = static_cast<uint32_t>(p.l_imm11);
                }
                break;
            case L_IBLTZ:
                if (static_cast<int16_t>(vi_get(is)) < 0) {
                    branch = true;
                    target = static_cast<uint32_t>(p.l_imm11);
                }
                break;
            case L_IBGTZ:
                if (static_cast<int16_t>(vi_get(is)) > 0) {
                    branch = true;
                    target = static_cast<uint32_t>(p.l_imm11);
                }
                break;
            case L_IBLEZ:
                if (static_cast<int16_t>(vi_get(is)) <= 0) {
                    branch = true;
                    target = static_cast<uint32_t>(p.l_imm11);
                }
                break;
            case L_IBGEZ:
                if (static_cast<int16_t>(vi_get(is)) >= 0) {
                    branch = true;
                    target = static_cast<uint32_t>(p.l_imm11);
                }
                break;
            case L_DIV: {
                if (flags_pending)
                    flush_flags();
                const float a = vin(fs_ptr[dest & 3u]), b = vin(ft_ptr[(dest >> 2) & 3u]);
                v->status &= ~0x30u;
                if (b == 0.0f) {
                    if (a == 0.0f)
                        v->status |= 0x10 | 0x400;
                    else
                        v->status |= 0x20 | 0x800;
                    v->q = bf(((fb(a) ^ fb(b)) & 0x80000000u) | 0x7F7FFFFFu);
                } else {
                    v->q = a / b;
                    uint32_t m = 0;
                    v->q = bf(norm(v->q, 0, m));
                }
                break;
            }
            case L_SQRT: {
                if (flags_pending)
                    flush_flags();
                const float b = vin(ft_ptr[(dest >> 2) & 3u]);
                v->status &= ~0x30u;
                if (b < 0.0f)
                    v->status |= 0x10 | 0x400;
                v->q = std::sqrt(std::fabs(b));
                break;
            }
            case L_RSQRT: {
                if (flags_pending)
                    flush_flags();
                const float a = vin(fs_ptr[dest & 3u]), b = vin(ft_ptr[(dest >> 2) & 3u]);
                v->status &= ~0x30u;
                if (b == 0.0f) {
                    v->status |= (a == 0.0f ? 0x10 | 0x400 : 0x20 | 0x800);
                    v->q = bf(((fb(a) ^ fb(b)) & 0x80000000u) | 0x7F7FFFFFu);
                } else {
                    if (b < 0.0f)
                        v->status |= 0x10 | 0x400;
                    v->q = a / std::sqrt(std::fabs(b));
                    uint32_t m = 0;
                    v->q = bf(norm(v->q, 0, m));
                }
                break;
            }
            case L_XGKICK:
                ++v->kicks;
                vu1_xgkick(v->data, vi_get(is));
                break;
            case L_XTOP:
                vi_set(it, static_cast<uint32_t>(v->top));
                break;
            case L_XITOP:
                vi_set(it, static_cast<uint32_t>(v->itop));
                break;
            case L_FCEQ:
                vi_set(1, (snap_clip & 0xFFFFFFu) == (load_lo(pc) & 0xFFFFFFu));
                break;
            case L_FCSET:
                v->clip = load_lo(pc) & 0xFFFFFFu;
                break;
            case L_FCAND:
                vi_set(1, (snap_clip & (load_lo(pc) & 0xFFFFFFu)) != 0);
                break;
            case L_FCOR:
                vi_set(1, ((snap_clip | (load_lo(pc) & 0xFFFFFFu)) & 0xFFFFFFu) == 0xFFFFFFu);
                break;
            case L_FSEQ:
                vi_set(it, (snap_status & 0xFFFu) == (p.l_imm15 & 0xFFFu));
                break;
            case L_FSSET:
                if (flags_pending)
                    flush_flags();
                v->status = (v->status & 0x3Fu) | (p.l_imm15 & 0xFC0u);
                sticky_zs = (v->status & 0xC0u) == 0xC0u;
                break;
            case L_FSAND:
                vi_set(it, snap_status & (p.l_imm15 & 0xFFFu));
                break;
            case L_FSOR:
                vi_set(it, snap_status | (p.l_imm15 & 0xFFFu));
                break;
            case L_FMEQ:
                vi_set(it, snap_mac == vi_get(is));
                break;
            case L_FMAND:
                vi_set(it, snap_mac & vi_get(is));
                break;
            case L_FMOR:
                vi_set(it, snap_mac | vi_get(is));
                break;
            case L_FCGET:
                vi_set(it, snap_clip & 0xFFFu);
                break;
            case L_RNEXT: {
                uint32_t x = ((v->r >> 4) ^ (v->r >> 22)) & 1u;
                v->r = 0x3F800000u | (((v->r << 1) | x) & 0x7FFFFFu);
                if (ft && dest) {
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            v->vf[ft][i] = v->r;
                    if (dest == 0xFu)
                        vf_clean |= (1u << ft);
                }
                break;
            }
            case L_RGET:
                if (ft && dest) {
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            v->vf[ft][i] = v->r;
                    if (dest == 0xFu)
                        vf_clean |= (1u << ft);
                }
                break;
            case L_RINIT:
                v->r = 0x3F800000u | (fs_ptr[dest & 3u] & 0x7FFFFFu);
                break;
            case L_RXOR:
                v->r = 0x3F800000u | ((v->r ^ fs_ptr[dest & 3u]) & 0x7FFFFFu);
                break;
            case L_MFP:
                if (ft && dest) {
                    const uint32_t pb = fb(v->p);
                    for (int i = 0; i < 4; ++i)
                        if (lane_on(dest, i))
                            v->vf[ft][i] = pb;
                    vf_clean &= ~(1u << ft);
                }
                break;
            case L_EFU:
                do_efu(v, p.l_imm15 & 0x7FFu, fs_ptr, dest & 3u);
                break;
            case L_UNKNOWN_OPC: {
                static int warn = 0;
                const uint32_t lo = load_lo(pc);
                if (warn++ < 10)
                    std::fprintf(stderr, "vu1: lower opcode 0x%02x not served (word 0x%08x)\n",
                                 lo >> 25, lo);
                break;
            }
            default:
                break;
            }
        }

        // Fast-path common straight-line instruction (no branch, no E-bit, no pending delay slot).
        if (__builtin_expect(!(pf & (PF_BRANCH | PF_EBIT)) && !pending && end_in < 0, 1)) {
            ++pc;
            continue;
        }

        bool new_branch = false;
        uint32_t new_tgt = 0;
        if (branch && !pending) {
            new_tgt = absolute ? (target & 0x7FFu)
                               : static_cast<uint32_t>(static_cast<int32_t>(pc) + 1 +
                                                       static_cast<int32_t>(target)) &
                                     0x7FFu;
            if (p.l_op == L_BAL || p.l_op == L_JALR)
                vi_set(p.l_ft & 15u, pc + 2);
            new_branch = true;
        }
        if (end_in == 0) {
            if (flags_pending)
                flush_flags();
            v->instructions += n + 1;
            v->tpc = pending ? pend_tgt : pc + 1;
            return;
        }
        if (end_in > 0)
            --end_in;
        if (pending) {
            pc = pend_tgt;
            pending = false;
        } else
            ++pc;
        if (new_branch) {
            pending = true;
            pend_tgt = new_tgt;
        }
        if ((pf & PF_EBIT) && end_in < 0)
            end_in = 0;
    }
    if (flags_pending)
        flush_flags();
    v->instructions += max_pairs;
    v->hit_limit = true;
    v->tpc = pc;
}
} // namespace

template <bool TrustedMicro>
static void execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs,
                             const VU1CompiledProgram *program) {
    Ctx c;
    c.v = v;
    bool pending = false;
    uint32_t pend_tgt = 0;
    int end_in = -1; // pairs left to run after the one with the E bit
    v->hit_limit = false;
    for (uint64_t n = 0; n < max_pairs; ++n) {
        pc &= 0x7FF;
        if (program && pc - program->entry < program->words.size()) {
            program->step(c, pc);
        } else {
            // Fall back cleanly to the interpreter for the remaining budget.
            if (pending || end_in >= 0) {
                uint64_t raw;
                std::memcpy(&raw, v->micro + pc * 8, 8);
                // Let the single-pair path run through standard upper/lower.
                const uint32_t lo = static_cast<uint32_t>(raw),
                               hi = static_cast<uint32_t>(raw >> 32);
                const uint32_t lower_opc = lo >> 25;
                if (!(hi & 0x80000000u) && (lower_opc == 1 || lower_opc == 0x40)) {
                    const uint32_t fs = (lo >> 11) & 31, ft = (lo >> 16) & 31;
                    std::memcpy(c.snap_vf[fs], v->vf[fs], sizeof v->vf[fs]);
                    if (ft != fs && lower_opc == 0x40)
                        std::memcpy(c.snap_vf[ft], v->vf[ft], sizeof v->vf[ft]);
                }
                c.snap_mac = v->mac;
                c.snap_status = v->status;
                c.snap_clip = v->clip;
                c.branch = false;
                c.absolute = false;
                c.lower_word = lo;
                c.upper_word = hi;
                if (hi & 0x80000000u)
                    v->i_reg = vin(lo);
                upper(c, hi, hi & 0x3Fu, (hi >> 6) & 31u);
                if (!(hi & 0x80000000u) && lo != 0x8000033Cu)
                    lower(c, lo, lower_opc, lo & 0x7FFu);
            } else {
                execute_interp<TrustedMicro>(v, pc, max_pairs - n);
                return;
            }
        }
        v->vf[0][0] = v->vf[0][1] = v->vf[0][2] = 0;
        v->vf[0][3] = 0x3F800000u;
        v->vi[0] = 0;
        ++v->instructions;
        bool new_branch = false;
        uint32_t new_tgt = 0;
        if (c.branch && !pending) {
            uint32_t opc = c.lower_word >> 25;
            new_tgt = c.absolute ? (c.target & 0x7FF)
                                 : (uint32_t)((int32_t)pc + 1 + (int32_t)c.target) & 0x7FF;
            if (opc == 0x21 || opc == 0x25) {
                uint32_t rt = (c.lower_word >> 16) & 15;
                if (rt)
                    v->vi[rt] = (uint16_t)(pc + 2);
            }
            new_branch = true;
        }
        if (end_in == 0) {
            v->tpc = pending ? pend_tgt : pc + 1;
            return;
        }
        if (end_in > 0)
            --end_in;
        if (pending) {
            pc = pend_tgt;
            pending = false;
        } else
            pc = pc + 1;
        if (new_branch) {
            pending = true;
            pend_tgt = new_tgt;
        }
        if ((c.upper_word & 0x40000000u) && end_in < 0)
            end_in = 0;
    }
    v->hit_limit = true;
    v->tpc = pc;
}

#ifndef VU1_NO_SHIM
static void vu1_decode_trusted(const uint8_t *micro) {
    for (uint32_t i = 0; i < 2048; ++i) {
        uint64_t raw;
        std::memcpy(&raw, micro + i * 8, 8);
        decode_pair_into(g_trusted_cache[i], raw);
    }
}

static void vu1_run_trusted(VU1 *v, uint32_t pc, uint64_t max_pairs, bool force_interp) {
    if (force_interp) {
        execute_interp<true>(v, pc, max_pairs);
        return;
    }
    const auto *program = max_pairs ? vu1_lookup_compiled(*v, pc) : nullptr;
    if (program)
        execute_compiled<true>(v, pc, max_pairs, program);
    else
        execute_interp<true>(v, pc, max_pairs);
}
#endif

void vu1_execute(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    execute_interp<false>(v, pc, max_pairs);
}

bool vu1_execute_compiled(VU1 *v, uint32_t pc, uint64_t max_pairs) {
    const auto *program = max_pairs ? vu1_lookup_compiled(*v, pc) : nullptr;
    if (program)
        execute_compiled<false>(v, pc, max_pairs, program);
    else
        execute_interp<false>(v, pc, max_pairs);
    return program != nullptr;
}
