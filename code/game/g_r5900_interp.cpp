// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_r5900_interp.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;
using Quad = __m128i;

struct Cpu {
    uint8_t *ram;
    R5900Context &c;
    PS2Runtime &rt;
    u32 w = 0, s = 0, t = 0, d = 0, h = 0, f = 0;
    u32 next = 0;
    bool delay = false, transfer = false;
    u64 reg(unsigned i) const {
        u64 v;
        std::memcpy(&v, &c.r[i], sizeof v);
        return v;
    }
    void put(unsigned i, u64 v) {
        if (i)
            std::memcpy(&c.r[i], &v, sizeof v);
    }
    void word(unsigned i, u32 v) {
        put(i, i32(v));
    }
    [[noreturn]] void unsupported() {
        char msg[100];
        std::snprintf(msg, sizeof msg, "Unsupported R5900 instruction 0x%08x at 0x%08x", w, c.pc);
        throw std::runtime_error(msg);
    }
    template <class T> T load(u32 a) {
        T v;
        const auto p = a & 0x1fffffffu;
        if (p <= PS2_RAM_SIZE - sizeof(T)) [[likely]] {
            std::memcpy(&v, ram + p, sizeof v);
            return v;
        }
        if (p < PS2_RAM_SIZE)
            rt.SignalException(&c, EXCEPTION_ADDRESS_ERROR);
        if constexpr (sizeof(T) == 1)
            return rt.Load8(ram, &c, a);
        if constexpr (sizeof(T) == 2)
            return rt.Load16(ram, &c, a);
        if constexpr (sizeof(T) == 4)
            return rt.Load32(ram, &c, a);
        if constexpr (sizeof(T) == 8)
            return rt.Load64(ram, &c, a);
        if constexpr (sizeof(T) == 16)
            return rt.Load128(ram, &c, a);
    }
    template <class T> void store(u32 a, T v) {
        const auto p = a & 0x1fffffffu;
        if (p <= PS2_RAM_SIZE - sizeof(T)) [[likely]] {
            std::memcpy(ram + p, &v, sizeof v);
            return;
        }
        if (p < PS2_RAM_SIZE)
            rt.SignalException(&c, EXCEPTION_ADDRESS_ERROR);
        if constexpr (sizeof(T) == 1)
            rt.Store8(ram, &c, a, v);
        if constexpr (sizeof(T) == 2)
            rt.Store16(ram, &c, a, v);
        if constexpr (sizeof(T) == 4)
            rt.Store32(ram, &c, a, v);
        if constexpr (sizeof(T) == 8)
            rt.Store64(ram, &c, a, v);
        if constexpr (sizeof(T) == 16)
            rt.Store128(ram, &c, a, v);
    }
    // Left transfers the high part of the register to the low part of the aligned word.
    template <class T> void merge(u32 a, bool left, bool write) {
        constexpr unsigned mask = sizeof(T) - 1;
        unsigned shift = 8 * (left ? mask - (a & mask) : a & mask);
        a &= ~mask;
        T mem = load<T>(a), r = reg(t), ones = ~T(0);
        if (write)
            store<T>(a, left ? (mem & ~(ones >> shift)) | (r >> shift)
                             : (mem & ~(ones << shift)) | (r << shift));
        else {
            T v = left ? (r & ~(ones << shift)) | (mem << shift)
                       : (r & ~(ones >> shift)) | (mem >> shift);
            if constexpr (sizeof(T) == 4)
                word(t, v);
            else
                put(t, v);
        }
    }
    void branch(bool take, bool likely = false) {
        if (!take && likely) {
            next = c.pc + 8;
            return;
        }
        delay = true;
        next = take ? c.pc + 4 + 4 * int16_t(w) : c.pc + 8;
    }
    void jump(u32 target, unsigned link) {
        if (link)
            word(link, c.pc + 8);
        delay = transfer = true;
        next = target;
    }
    void product(bool bank, bool uns, bool add, bool divide) {
        auto &lo = bank ? c.lo1 : c.lo;
        auto &hi = bank ? c.hi1 : c.hi;
        u32 a = reg(s), b = reg(t);
        if (divide) {
            if (!b) {
                lo = !uns && i32(a) < 0 ? 1 : ~u64(0);
                hi = i32(a);
            } else if (uns) {
                lo = i32(a / b);
                hi = i32(a % b);
            } else {
                lo = i32(i64(i32(a)) / i32(b));
                hi = i32(i64(i32(a)) % i32(b));
            }
            return;
        }
        u64 p = uns ? u64(a) * b : u64(i64(i32(a)) * i32(b));
        if (add)
            p += (hi << 32) | u32(lo);
        hi = i32(p >> 32);
        lo = i32(p);
        put(d, lo);
    }
    void special(u64 a, u64 b) {
        switch (f) {
        case 0:
            word(d, u32(b) << h);
            break;
        case 2:
            word(d, u32(b) >> h);
            break;
        case 3:
            word(d, i32(b) >> h);
            break;
        case 4:
            word(d, u32(b) << (a & 31));
            break;
        case 6:
            word(d, u32(b) >> (a & 31));
            break;
        case 7:
            word(d, i32(b) >> (a & 31));
            break;
        case 8:
        case 9:
            jump(a, f == 9 ? d : 0);
            break;
        case 10:
        case 11:
            if (bool(b) == (f == 11))
                put(d, a);
            break;
        case 12:
            rt.handleSyscall(ram, &c, (w >> 6) & 0xfffff);
            break;
        case 13:
            rt.handleBreak(ram, &c);
            break;
        case 15:
            break; // sync on a single EE
        case 16:
            put(d, c.hi);
            break;
        case 17:
            c.hi = a;
            break;
        case 18:
            put(d, c.lo);
            break;
        case 19:
            c.lo = a;
            break;
        case 20:
            put(d, b << (a & 63));
            break;
        case 22:
            put(d, b >> (a & 63));
            break;
        case 23:
            put(d, i64(b) >> (a & 63));
            break;
        case 24:
        case 25:
        case 26:
        case 27:
            product(false, f & 1, false, f & 2);
            break;
        case 32:
        case 33:
            word(d, a + b);
            break;
        case 34:
        case 35:
            word(d, a - b);
            break;
        case 36:
            put(d, a & b);
            break;
        case 37:
            put(d, a | b);
            break;
        case 38:
            put(d, a ^ b);
            break;
        case 39:
            put(d, ~(a | b));
            break;
        case 40:
            put(d, c.sa);
            break;
        case 41:
            c.sa = a;
            break;
        case 42:
            put(d, i64(a) < i64(b));
            break;
        case 43:
            put(d, a < b);
            break;
        case 44:
        case 45:
            put(d, a + b);
            break;
        case 46:
        case 47:
            put(d, a - b);
            break;
        case 48:
        case 49:
        case 50:
        case 51:
        case 52:
        case 54:
            if (f == 48   ? i64(a) >= i64(b)
                : f == 49 ? a >= b
                : f == 50 ? i64(a) < i64(b)
                : f == 51 ? a < b
                : f == 52 ? a == b
                          : a != b)
                rt.SignalException(&c, EXCEPTION_TRAP);
            break;
        case 56:
        case 60:
            put(d, b << (h + (f == 60 ? 32 : 0)));
            break;
        case 58:
        case 62:
            put(d, b >> (h + (f == 62 ? 32 : 0)));
            break;
        case 59:
        case 63:
            put(d, i64(b) >> (h + (f == 63 ? 32 : 0)));
            break;
        default:
            unsupported();
        }
    }
    void cop0() {
        u32 *regs[] = {&c.cop0_index,    &c.cop0_random,   &c.cop0_entrylo0, &c.cop0_entrylo1,
                       &c.cop0_context,  &c.cop0_pagemask, &c.cop0_wired,    nullptr,
                       &c.cop0_badvaddr, &c.cop0_count,    &c.cop0_entryhi,  &c.cop0_compare,
                       &c.cop0_status,   &c.cop0_cause,    &c.cop0_epc,      &c.cop0_prid,
                       &c.cop0_config,   nullptr,          nullptr,          nullptr,
                       nullptr,          nullptr,          nullptr,          &c.cop0_badpaddr,
                       &c.cop0_debug,    &c.cop0_perf,     nullptr,          nullptr,
                       &c.cop0_taglo,    &c.cop0_taghi,    &c.cop0_errorepc, nullptr};
        if (s == 0 && regs[d])
            word(t, *regs[d]);
        else if (s == 4 && regs[d])
            *regs[d] = reg(t);
        else if (s == 16 && f == 56)
            c.cop0_status |= 0x10000;
        else if (s == 16 && f == 57)
            c.cop0_status &= ~0x10000u;
        else if (s == 16 && f == 24) {
            bool err = c.cop0_status & 4;
            next = err ? c.cop0_errorepc : c.cop0_epc;
            c.cop0_status &= ~(err ? 4u : 2u);
        } else if (s == 8)
            branch(!(t & 1), t & 2);
        else
            unsupported();
    }
    static i32 truncate(float x) {
        if (x >= 2147483648.f)
            return INT32_MAX;
        if (!(x > -2147483648.f))
            return INT32_MIN;
        return i32(x);
    }
    void cop1() {
        constexpr u32 condition = 1 << 23;
        float x = c.f[d], y = c.f[t];
        auto &z = c.f[h];
        switch (s) {
        case 0:
            word(t, std::bit_cast<u32>(x));
            return;
        case 2:
            word(t, d == 31 ? c.fcr31 : 0x2e00);
            return;
        case 4:
            c.f[d] = std::bit_cast<float>(u32(reg(t)));
            return;
        case 6:
            if (d == 31)
                c.fcr31 = reg(t);
            return;
        case 8:
            branch(bool(c.fcr31 & condition) == bool(t & 1), t & 2);
            return;
        case 20:
            if (f != 32)
                unsupported();
            z = float(std::bit_cast<i32>(x));
            return;
        case 16:
            break;
        default:
            unsupported();
        }
        switch (f) {
        case 0:
            z = x + y;
            break;
        case 1:
            z = x - y;
            break;
        case 2:
            z = x * y;
            break;
        case 3:
            z = x / y;
            break;
        case 4:
            z = std::sqrt(std::abs(y));
            break;
        case 5:
            z = std::abs(x);
            break;
        case 6:
            z = x;
            break;
        case 7:
            z = -x;
            break;
        case 22:
            z = x / std::sqrt(std::abs(y));
            break;
        case 24:
            c.f_acc = x + y;
            break;
        case 25:
            c.f_acc = x - y;
            break;
        case 26:
            c.f_acc = x * y;
            break;
        case 28:
            z = c.f_acc + x * y;
            break;
        case 29:
            z = c.f_acc - x * y;
            break;
        case 30:
            c.f_acc += x * y;
            break;
        case 31:
            c.f_acc -= x * y;
            break;
        case 36:
            z = std::bit_cast<float>(truncate(x));
            break;
        case 40:
            z = std::max(x, y);
            break;
        case 41:
            z = std::min(x, y);
            break;
        case 48:
        case 50:
        case 52:
        case 54: {
            bool value = f == 50 ? x == y : f == 52 ? x < y : f == 54 && x <= y;
            c.fcr31 = (c.fcr31 & ~condition) | (value ? condition : 0);
            break;
        }
        default:
            unsupported();
        }
    }
    void mmi() {
        auto a = c.r[s], b = c.r[t];
        auto &z = c.r[d];
        switch (f) {
        case 0:
        case 1:
        case 32:
        case 33:
            product(f & 32, f & 1, true, false);
            return;
        case 4:
            for (int i = 0; i < 2; i++) {
                u32 v = u32(reg(s) >> (32 * i));
                auto n = std::countl_zero(i32(v) < 0 ? ~v : v) - 1;
                z = i ? _mm_insert_epi32(z, n, 1) : _mm_insert_epi32(z, n, 0);
            }
            return;
        case 16:
            put(d, c.hi1);
            return;
        case 17:
            c.hi1 = reg(s);
            return;
        case 18:
            put(d, c.lo1);
            return;
        case 19:
            c.lo1 = reg(s);
            return;
        case 24:
        case 25:
        case 26:
        case 27:
            product(true, f & 1, false, f & 2);
            return;
        case 48: // PMFHL
            if (h == 0)
                z = _mm_set_epi32(c.hi1, c.lo1, c.hi, c.lo);
            else if (h == 1)
                z = _mm_set_epi32(c.hi1 >> 32, c.lo1 >> 32, c.hi >> 32, c.lo >> 32);
            else
                unsupported();
            return;
        case 49: { // PMTHL.LW leaves odd words intact.
            if (h != 0)
                unsupported();
            auto replace = [](u64 &lane, u32 value) {
                lane = (lane & 0xffffffff00000000ULL) | value;
            };
            replace(c.lo, _mm_extract_epi32(a, 0));
            replace(c.hi, _mm_extract_epi32(a, 1));
            replace(c.lo1, _mm_extract_epi32(a, 2));
            replace(c.hi1, _mm_extract_epi32(a, 3));
            return;
        }
        case 52:
            z = _mm_sll_epi16(b, _mm_cvtsi32_si128(h));
            return;
        case 54:
            z = _mm_srl_epi16(b, _mm_cvtsi32_si128(h));
            return;
        case 55:
            z = _mm_sra_epi16(b, _mm_cvtsi32_si128(h));
            return;
        case 60:
            z = _mm_sll_epi32(b, _mm_cvtsi32_si128(h));
            return;
        case 62:
            z = _mm_srl_epi32(b, _mm_cvtsi32_si128(h));
            return;
        case 63:
            z = _mm_sra_epi32(b, _mm_cvtsi32_si128(h));
            return;
        case 8:
        case 40:
        case 9:
        case 41:
            break;
        default:
            unsupported();
        }
        // MMI0 through MMI3 share the shift field as a secondary opcode.
        switch (((f & 1) * 2 + (f >> 5)) * 32 + h) {
        case 0:
            z = _mm_add_epi32(a, b);
            break;
        case 1:
            z = _mm_sub_epi32(a, b);
            break;
        case 2:
            z = _mm_cmpgt_epi32(a, b);
            break;
        case 3:
            z = _mm_max_epi32(a, b);
            break;
        case 4:
            z = _mm_add_epi16(a, b);
            break;
        case 5:
            z = _mm_sub_epi16(a, b);
            break;
        case 6:
            z = _mm_cmpgt_epi16(a, b);
            break;
        case 7:
            z = _mm_max_epi16(a, b);
            break;
        case 8:
            z = _mm_add_epi8(a, b);
            break;
        case 9:
            z = _mm_sub_epi8(a, b);
            break;
        case 10:
            z = _mm_cmpgt_epi8(a, b);
            break;
        case 18:
            z = _mm_unpacklo_epi32(b, a);
            break;
        case 19:
            z = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(b), _mm_castsi128_ps(a), 0x88));
            break;
        case 20:
            z = _mm_adds_epi16(a, b);
            break;
        case 21:
            z = _mm_subs_epi16(a, b);
            break;
        case 22:
            z = _mm_unpacklo_epi16(b, a);
            break;
        case 23:
            z = _mm_packus_epi32(_mm_and_si128(b, _mm_set1_epi32(65535)),
                                 _mm_and_si128(a, _mm_set1_epi32(65535)));
            break;
        case 24:
            z = _mm_adds_epi8(a, b);
            break;
        case 25:
            z = _mm_subs_epi8(a, b);
            break;
        case 26:
            z = _mm_unpacklo_epi8(b, a);
            break;
        case 27:
            z = _mm_packus_epi16(_mm_and_si128(b, _mm_set1_epi16(255)),
                                 _mm_and_si128(a, _mm_set1_epi16(255)));
            break;
        case 33:
            z = _mm_abs_epi32(b);
            break;
        case 34:
            z = _mm_cmpeq_epi32(a, b);
            break;
        case 35:
            z = _mm_min_epi32(a, b);
            break;
        case 37:
            z = _mm_abs_epi16(b);
            break;
        case 38:
            z = _mm_cmpeq_epi16(a, b);
            break;
        case 39:
            z = _mm_min_epi16(a, b);
            break;
        case 42:
            z = _mm_cmpeq_epi8(a, b);
            break;
        case 50:
            z = _mm_unpackhi_epi32(b, a);
            break;
        case 52:
            z = _mm_adds_epu16(a, b);
            break;
        case 53:
            z = _mm_subs_epu16(a, b);
            break;
        case 54:
            z = _mm_unpackhi_epi16(b, a);
            break;
        case 56:
            z = _mm_adds_epu8(a, b);
            break;
        case 57:
            z = _mm_subs_epu8(a, b);
            break;
        case 58:
            z = _mm_unpackhi_epi8(b, a);
            break;
        case 59: {
            uint8_t bytes[32];
            std::memcpy(bytes, &b, 16);
            std::memcpy(bytes + 16, &a, 16);
            std::memcpy(&z, bytes + (c.sa & 15), 16);
            break;
        }
        case 64:
        case 68:
        case 76:
        case 96:
        case 108: {
            bool uns = f == 41;
            z = uns ? _mm_mul_epu32(a, b) : _mm_mul_epi32(a, b);
            if (h != 12) {
                auto acc = _mm_set_epi32(c.hi1, c.lo1, c.hi, c.lo);
                z = h == 4 ? _mm_sub_epi64(acc, z) : _mm_add_epi64(acc, z);
            }
            c.lo = i32(_mm_extract_epi32(z, 0));
            c.hi = i32(_mm_extract_epi32(z, 1));
            c.lo1 = i32(_mm_extract_epi32(z, 2));
            c.hi1 = i32(_mm_extract_epi32(z, 3));
            break;
        }
        case 72:
            z = _mm_set_epi64x(c.hi1, c.hi);
            break;
        case 73:
            z = _mm_set_epi64x(c.lo1, c.lo);
            break;
        case 78:
            z = _mm_unpacklo_epi64(b, a);
            break;
        case 82:
            z = _mm_and_si128(a, b);
            break;
        case 83:
            z = _mm_xor_si128(a, b);
            break;
        case 92: { // PMULTH stores all eight signed products across LO and HI.
            auto low = _mm_mullo_epi16(a, b), high = _mm_mulhi_epi16(a, b);
            auto first = _mm_unpacklo_epi16(low, high), second = _mm_unpackhi_epi16(low, high);
            c.lo = _mm_cvtsi128_si64(first);
            c.hi = _mm_extract_epi64(first, 1);
            c.lo1 = _mm_cvtsi128_si64(second);
            c.hi1 = _mm_extract_epi64(second, 1);
            z = _mm_castps_si128(
                _mm_shuffle_ps(_mm_castsi128_ps(first), _mm_castsi128_ps(second), 0x88));
            break;
        }
        case 104:
            c.hi = reg(s);
            c.hi1 = _mm_extract_epi64(a, 1);
            break;
        case 105:
            c.lo = reg(s);
            c.lo1 = _mm_extract_epi64(a, 1);
            break;
        case 110:
            z = _mm_unpackhi_epi64(a, b);
            break;
        case 114:
            z = _mm_or_si128(a, b);
            break;
        case 115:
            z = _mm_xor_si128(_mm_or_si128(a, b), _mm_set1_epi32(-1));
            break;
        case 123:
            z = _mm_shufflehi_epi16(_mm_shufflelo_epi16(b, 0), 0);
            break;
        default:
            unsupported();
        }
    }
    void cop2() {
        auto &v = c.vu0_vf;
        switch (s) {
        case 1:
            if (t)
                c.r[t] = _mm_castps_si128(v[d]);
            return;
        case 2:
            word(t, d < 16    ? c.vi[d]
                    : d == 16 ? c.vu0_status
                    : d == 17 ? c.vu0_mac_flags
                    : d == 18 ? c.vu0_clip_flags
                    : d == 22 ? std::bit_cast<u32>(c.vu0_q)
                              : c.cop2_ccr[d]);
            return;
        case 5:
            if (d)
                v[d] = _mm_castsi128_ps(c.r[t]);
            return;
        case 6:
            if (d && d < 16)
                c.vi[d] = reg(t);
            else if (d >= 16) {
                c.cop2_ccr[d] = reg(t);
                if (d == 16)
                    c.vu0_status = reg(t);
                if (d == 18)
                    c.vu0_clip_flags = reg(t);
                if (d == 21)
                    c.vu0_i = std::bit_cast<float>(u32(reg(t)));
                if (d == 22)
                    c.vu0_q = std::bit_cast<float>(u32(reg(t)));
            }
            return;
        case 8:
            branch(!(t & 1), t & 2);
            return;
        default:
            if (s < 16)
                unsupported();
        }
        if (f == 56 || f == 57) {
            rt.executeVU0Microprogram(ram, &c, f == 56 ? ((w >> 6) & 32767) : c.cop2_ccr[27]);
            return;
        }
        if (f >= 48 && f < 56) {
            auto a = c.vi[d & 15], b = c.vi[t & 15];
            auto &out = c.vi[(f == 50 ? t : h) & 15];
            switch (f) {
            case 48:
                out = a + b;
                break;
            case 49:
                out = a - b;
                break;
            case 50:
                out = a + int(h) - (h & 16 ? 32 : 0);
                break;
            case 52:
                out = a & b;
                break;
            case 53:
                out = a | b;
                break;
            default:
                unsupported();
            }
            c.vi[0] = 0;
            return;
        }
        bool acc = f >= 60;
        unsigned op = acc ? 4 * h + (f & 3) : f;
        auto x = v[d], y = v[t], z = c.vu0_acc;
        unsigned dest = h;
        if (acc && op >= 56 && op <= 59) {
            auto a = x[s & 3], b = y[(s >> 2) & 3];
            if (op == 56)
                c.vu0_q = a / b;
            if (op == 57)
                c.vu0_q = std::sqrt(std::abs(b));
            if (op == 58)
                c.vu0_q = a / std::sqrt(std::abs(b));
            return;
        }
        if (acc && op == 60) { // VMTIR
            if (t & 15)
                c.vi[t & 15] = std::bit_cast<u32>(x[s & 3]);
            return;
        }
        if (acc && op == 47)
            return;
        if (acc && op == 31) {
            unsigned clip = 0;
            for (int i = 0; i < 3; i++) {
                if (x[i] > std::abs(y[3]))
                    clip |= 1 << (2 * i);
                if (x[i] < -std::abs(y[3]))
                    clip |= 2 << (2 * i);
            }
            c.vu0_clip_flags = ((c.vu0_clip_flags << 6) | clip) & 0xffffff;
            return;
        }
        if (acc && ((op >= 16 && op <= 23) || op == 29 || op == 48 || op == 49 || op == 61)) {
            dest = t;
            acc = false;
        } else if (acc)
            z = c.vu0_acc;
        bool special = f >= 60;
        const unsigned mask = s & 15u;
        if (!mask)
            return;
        if ((!special && op <= 47 && op != 46) ||
            (special && (op < 16 || (op >= 24 && op < 46 && op != 29)))) {
            __m128 vb;
            if (op < 28) {
                alignas(16) float yf[4];
                _mm_store_ps(yf, y);
                vb = _mm_set1_ps(yf[op & 3]);
            } else if (op < 40) {
                vb = _mm_set1_ps(
                    (op == 28 || op == 32 || op == 33 || op == 36 || op == 37) ? c.vu0_q : c.vu0_i);
            } else {
                vb = y;
            }
            __m128 vres;
            if (op < 4 || op == 32 || op == 34 || op == 40)
                vres = _mm_add_ps(x, vb);
            else if (op < 8 || op == 36 || op == 38 || op == 44)
                vres = _mm_sub_ps(x, vb);
            else if (op < 12 || op == 33 || op == 35 || op == 41)
                vres = _mm_add_ps(c.vu0_acc, _mm_mul_ps(x, vb));
            else if (op < 16 || op == 37 || op == 39 || op == 45)
                vres = _mm_sub_ps(c.vu0_acc, _mm_mul_ps(x, vb));
            else if (op < 20 || op == 29 || op == 43)
                vres = _mm_blendv_ps(x, vb, _mm_cmplt_ps(x, vb));
            else if (op < 24 || op == 31 || op == 47)
                vres = _mm_blendv_ps(x, vb, _mm_cmplt_ps(vb, x));
            else
                vres = _mm_mul_ps(x, vb);
            alignas(16) static constexpr uint32_t kMask[16][4] = {
                {0u, 0u, 0u, 0u},   {0u, 0u, 0u, ~0u},   {0u, 0u, ~0u, 0u},   {0u, 0u, ~0u, ~0u},
                {0u, ~0u, 0u, 0u},  {0u, ~0u, 0u, ~0u},  {0u, ~0u, ~0u, 0u},  {0u, ~0u, ~0u, ~0u},
                {~0u, 0u, 0u, 0u},  {~0u, 0u, 0u, ~0u},  {~0u, 0u, ~0u, 0u},  {~0u, 0u, ~0u, ~0u},
                {~0u, ~0u, 0u, 0u}, {~0u, ~0u, 0u, ~0u}, {~0u, ~0u, ~0u, 0u}, {~0u, ~0u, ~0u, ~0u},
            };
            if (acc) {
                c.vu0_acc =
                    mask == 15u
                        ? vres
                        : _mm_blendv_ps(c.vu0_acc, vres,
                                        _mm_castsi128_ps(_mm_load_si128(
                                            reinterpret_cast<const __m128i *>(kMask[mask]))));
            } else if (dest) {
                v[dest] = mask == 15u
                              ? vres
                              : _mm_blendv_ps(v[dest], vres,
                                              _mm_castsi128_ps(_mm_load_si128(
                                                  reinterpret_cast<const __m128i *>(kMask[mask]))));
            }
            return;
        }
        for (unsigned i = 0; i < 4; i++) {
            if (!(s & (8 >> i)))
                continue;
            float a = x[i];
            if (special && op >= 16 && op <= 23) {
                constexpr int bits[] = {0, 4, 12, 15};
                float scale = float(1 << bits[op & 3]);
                z[i] = op < 20 ? float(std::bit_cast<i32>(a)) / scale
                               : std::bit_cast<float>(truncate(a * scale));
            } else if (special && op == 29)
                z[i] = std::abs(a);
            else if (op == 48 || op == 49)
                z[i] = x[(i + (op == 49)) & 3];
            else if (op == 61)
                z[i] = std::bit_cast<float>(i32(int16_t(c.vi[d & 15])));
            else if (op == 46) {
                float p = x[(i + 1) % 3] * y[(i + 2) % 3];
                z[i] = acc ? p : c.vu0_acc[i] - p;
            } else
                unsupported();
        }
        for (unsigned i = 0; i < 4; i++)
            if (s & (8 >> i)) {
                if (acc)
                    c.vu0_acc[i] = z[i];
                else if (dest)
                    v[dest][i] = z[i];
            }
    }
    void execute(u32 instruction) {
        w = instruction;
        ++c.insn_count;
        ++c.cop0_count;
        // SLL zero, zero, 0 is the architectural NOP, including in delay slots.
        if (!w)
            return;
        const u32 op = w >> 26;
        s = (w >> 21) & 31;
        t = (w >> 16) & 31;
        if (op == 9) {
            word(t, u32(reg(s)) + i32(int16_t(w)));
            return;
        }
        if (op == 35) {
            word(t, load<u32>(u32(reg(s)) + i32(int16_t(w))));
            return;
        }
        if (op == 43) {
            store(u32(reg(s)) + i32(int16_t(w)), u32(reg(t)));
            return;
        }
        d = (w >> 11) & 31;
        h = (w >> 6) & 31;
        f = w & 63;
        switch (op) {
        case 0:
            special(reg(s), reg(t));
            break;
        case 1: {
            const u64 a = reg(s), imm = i64(int16_t(w));
            if (t == 24)
                c.sa = (a ^ imm) & 15;
            else if (t == 25)
                c.sa = ((a ^ imm) & 7) * 2;
            else if ((t & 12) == 0) {
                if (t & 16) {
                    word(31, c.pc + 8);
                    transfer = true;
                }
                branch((i64(a) >= 0) == bool(t & 1), t & 2);
            } else
                unsupported();
            break;
        }
        case 2:
        case 3:
            jump(((c.pc + 4) & 0xf0000000) | ((w & 0x3ffffff) << 2), op == 3 ? 31 : 0);
            break;
        case 4:
        case 20:
            branch(reg(s) == reg(t), op & 16);
            break;
        case 5:
        case 21:
            branch(reg(s) != reg(t), op & 16);
            break;
        case 6:
        case 22:
            branch(i64(reg(s)) <= 0, op & 16);
            break;
        case 7:
        case 23:
            branch(i64(reg(s)) > 0, op & 16);
            break;
        case 8:
            word(t, u32(reg(s)) + i32(int16_t(w)));
            break;
        case 10:
            put(t, i64(reg(s)) < i64(int16_t(w)));
            break;
        case 11:
            put(t, reg(s) < u64(i64(int16_t(w))));
            break;
        case 12:
            put(t, reg(s) & uint16_t(w));
            break;
        case 13:
            put(t, reg(s) | uint16_t(w));
            break;
        case 14:
            put(t, reg(s) ^ uint16_t(w));
            break;
        case 15:
            word(t, w << 16);
            break;
        case 16:
            cop0();
            break;
        case 17:
            cop1();
            break;
        case 18:
            cop2();
            break;
        case 24:
        case 25:
            put(t, reg(s) + i64(int16_t(w)));
            break;
        case 26:
        case 27:
            merge<u64>(u32(reg(s)) + i32(int16_t(w)), op == 26, false);
            break;
        case 28:
            mmi();
            if (!d)
                c.r[0] = _mm_setzero_si128();
            break;
        case 30: {
            const u32 addr = u32(reg(s)) + i32(int16_t(w));
            const auto q = load<Quad>(addr & ~15u);
            if (t)
                c.r[t] = q;
            break;
        }
        case 31:
            store((u32(reg(s)) + i32(int16_t(w))) & ~15u, c.r[t]);
            break;
        case 32:
            put(t, int8_t(load<uint8_t>(u32(reg(s)) + i32(int16_t(w)))));
            break;
        case 33:
            put(t, int16_t(load<uint16_t>(u32(reg(s)) + i32(int16_t(w)))));
            break;
        case 34:
        case 38:
            merge<u32>(u32(reg(s)) + i32(int16_t(w)), op == 34, false);
            break;
        case 36:
            put(t, load<uint8_t>(u32(reg(s)) + i32(int16_t(w))));
            break;
        case 37:
            put(t, load<uint16_t>(u32(reg(s)) + i32(int16_t(w))));
            break;
        case 39:
            put(t, load<u32>(u32(reg(s)) + i32(int16_t(w))));
            break;
        case 40:
            store(u32(reg(s)) + i32(int16_t(w)), uint8_t(reg(t)));
            break;
        case 41:
            store(u32(reg(s)) + i32(int16_t(w)), uint16_t(reg(t)));
            break;
        case 42:
        case 46:
            merge<u32>(u32(reg(s)) + i32(int16_t(w)), op == 42, true);
            break;
        case 44:
        case 45:
            merge<u64>(u32(reg(s)) + i32(int16_t(w)), op == 44, true);
            break;
        case 47:
        case 51:
            break; // cache and prefetch
        case 49:
            c.f[t] = std::bit_cast<float>(load<u32>(u32(reg(s)) + i32(int16_t(w))));
            break;
        case 54: {
            auto q = load<Quad>((u32(reg(s)) + i32(int16_t(w))) & ~15u);
            if (t)
                c.vu0_vf[t] = _mm_castsi128_ps(q);
            break;
        }
        case 55:
            put(t, load<u64>(u32(reg(s)) + i32(int16_t(w))));
            break;
        case 57:
            store(u32(reg(s)) + i32(int16_t(w)), std::bit_cast<u32>(c.f[t]));
            break;
        case 62:
            store((u32(reg(s)) + i32(int16_t(w))) & ~15u, _mm_castps_si128(c.vu0_vf[t]));
            break;
        case 63:
            store(u32(reg(s)) + i32(int16_t(w)), reg(t));
            break;
        default:
            unsupported();
        }
    }
    void run() {
        c.r[0] = _mm_setzero_si128();
        const u32 resume = reg(31);
        u32 promote_count = 0;
        const game_native_fn *promote = game_promote_table(&promote_count);
        bool lookup = true;
        while (!rt.stopRequested) {
            u32 pc = c.pc, physical = pc & 0x1fffffff;
            if ((pc & 3) || physical >= PS2_RAM_SIZE)
                rt.SignalException(&c, EXCEPTION_ADDRESS_ERROR);
            if (lookup) {
                game_native_fn fn = nullptr;
                const u32 base = g_ps2RecompiledFunctionTableBase;
                if (physical >= base && physical < g_ps2RecompiledFunctionTableEnd) {
                    const u32 slot = (physical - base) >> 2;
                    if (slot < promote_count)
                        fn = promote[slot];
                    if (!fn) {
                        fn = g_ps2RecompiledFunctionTable[slot];
                        if (!fn)
                            rt.SignalException(&c, EXCEPTION_ADDRESS_ERROR);
                    }
                }
                if (fn && fn != r5900_interpret) {
                    rt.dispatchGuestBranch(ram, &c,
                                           {pc, pc, uint32_t(reg(31)),
                                            PS2Runtime::GuestBranchKind::DirectCall,
                                            "interpreter"});
                    if (c.pc == resume)
                        return;
                    c.r[0] = _mm_setzero_si128();
                    promote = game_promote_table(&promote_count);
                    continue;
                }
            }
            next = pc + 4;
            delay = transfer = false;
            // The aligned main instruction is already checked above. A delay
            // slot can cross the end of RAM and still needs a mapped load.
            u32 instruction;
            std::memcpy(&instruction, ram + physical, sizeof instruction);
            execute(instruction);
            lookup = transfer;
            if (delay) {
                c.branch_pc = pc;
                c.in_delay_slot = true;
                c.pc = pc + 4;
                execute(load<u32>(c.pc));
                c.in_delay_slot = false;
                if (transfer && next == resume) {
                    c.pc = next;
                    return;
                }
                if (next <= pc) {
                    rt.interpretedPC = pc;
                    rt.eeCheckpointDue();
                }
            }
            c.pc = next;
        }
    }
};
} // namespace

void r5900_interpret(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    Cpu{ram, *ctx, *rt}.run();
}
