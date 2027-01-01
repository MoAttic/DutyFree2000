// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_r5900_interp.h"
#include "sys/sys_ps2_float.h"
#include <bit>
#include <cstdio>
#include <stdexcept>
extern "C" {
#include <motech/text.h>
}

namespace {
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;
using Quad = __m128i;

/** The low word of a HI or LO lane as the signed lane of an SSE integer vector. */
constexpr int lane(u64 v) {
    return static_cast<int>(static_cast<u32>(v));
}

/** A HI or LO lane as the signed 64 bit lane of an SSE integer vector. */
constexpr long long lane64(u64 v) {
    return static_cast<long long>(v);
}

/** The byte widths of the guest memory accesses. */
enum Width : size_t {
    kByteWidth = 1,
    kHalfWidth = 2,
    kWordWidth = 4,
    kDoubleWidth = 8,
    kQuadWidth = 16
};

/** The primary opcode field of an instruction word. */
enum Opcode : u32 {
    kOpSpecial = 0,
    kOpRegimm = 1,
    kOpJ = 2,
    kOpJal = 3,
    kOpBeq = 4,
    kOpBne = 5,
    kOpBlez = 6,
    kOpBgtz = 7,
    kOpAddi = 8,
    kOpAddiu = 9,
    kOpSlti = 10,
    kOpSltiu = 11,
    kOpAndi = 12,
    kOpOri = 13,
    kOpXori = 14,
    kOpLui = 15,
    kOpCop0 = 16,
    kOpCop1 = 17,
    kOpCop2 = 18,
    kOpBeql = 20,
    kOpBnel = 21,
    kOpBlezl = 22,
    kOpBgtzl = 23,
    kOpDaddi = 24,
    kOpDaddiu = 25,
    kOpLdl = 26,
    kOpLdr = 27,
    kOpMmi = 28,
    kOpLq = 30,
    kOpSq = 31,
    kOpLb = 32,
    kOpLh = 33,
    kOpLwl = 34,
    kOpLw = 35,
    kOpLbu = 36,
    kOpLhu = 37,
    kOpLwr = 38,
    kOpLwu = 39,
    kOpSb = 40,
    kOpSh = 41,
    kOpSwl = 42,
    kOpSw = 43,
    kOpSdl = 44,
    kOpSdr = 45,
    kOpSwr = 46,
    kOpCache = 47,
    kOpLwc1 = 49,
    kOpPref = 51,
    kOpLqc2 = 54,
    kOpLd = 55,
    kOpSwc1 = 57,
    kOpSqc2 = 62,
    kOpSd = 63
};

/** The function field of a SPECIAL instruction. */
enum SpecialFn : u32 {
    kFnSll = 0,
    kFnSrl = 2,
    kFnSra = 3,
    kFnSllv = 4,
    kFnSrlv = 6,
    kFnSrav = 7,
    kFnJr = 8,
    kFnJalr = 9,
    kFnMovz = 10,
    kFnMovn = 11,
    kFnSyscall = 12,
    kFnBreak = 13,
    kFnSync = 15,
    kFnMfhi = 16,
    kFnMthi = 17,
    kFnMflo = 18,
    kFnMtlo = 19,
    kFnDsllv = 20,
    kFnDsrlv = 22,
    kFnDsrav = 23,
    kFnMult = 24,
    kFnMultu = 25,
    kFnDiv = 26,
    kFnDivu = 27,
    kFnAdd = 32,
    kFnAddu = 33,
    kFnSub = 34,
    kFnSubu = 35,
    kFnAnd = 36,
    kFnOr = 37,
    kFnXor = 38,
    kFnNor = 39,
    kFnMfsa = 40,
    kFnMtsa = 41,
    kFnSlt = 42,
    kFnSltu = 43,
    kFnDadd = 44,
    kFnDaddu = 45,
    kFnDsub = 46,
    kFnDsubu = 47,
    kFnTge = 48,
    kFnTgeu = 49,
    kFnTlt = 50,
    kFnTltu = 51,
    kFnTeq = 52,
    kFnTne = 54,
    kFnDsll = 56,
    kFnDsrl = 58,
    kFnDsra = 59,
    kFnDsll32 = 60,
    kFnDsrl32 = 62,
    kFnDsra32 = 63
};

/** The register and function fields that select a coprocessor 0 operation. */
enum Cop0Field : u32 {
    kCop0Mfc0 = 0,
    kCop0Mtc0 = 4,
    kCop0Bc0 = 8,
    kCop0Co = 16,
    kCop0Eret = 24,
    kCop0Ei = 56,
    kCop0Di = 57
};

/** The format field of a coprocessor 1 instruction. */
enum Cop1Format : u32 {
    kCop1Mfc1 = 0,
    kCop1Cfc1 = 2,
    kCop1Mtc1 = 4,
    kCop1Ctc1 = 6,
    kCop1Bc1 = 8,
    kCop1Single = 16,
    kCop1Word = 20
};

/** The function field of a single precision coprocessor 1 instruction. */
enum Cop1Fn : u32 {
    kCop1Add = 0,
    kCop1Sub = 1,
    kCop1Mul = 2,
    kCop1Div = 3,
    kCop1Sqrt = 4,
    kCop1Abs = 5,
    kCop1Mov = 6,
    kCop1Neg = 7,
    kCop1Rsqrt = 22,
    kCop1Adda = 24,
    kCop1Suba = 25,
    kCop1Mula = 26,
    kCop1Madd = 28,
    kCop1Msub = 29,
    kCop1Madda = 30,
    kCop1Msuba = 31,
    kCop1CvtS = 32,
    kCop1CvtW = 36,
    kCop1Max = 40,
    kCop1Min = 41,
    kCop1CompareFalse = 48,
    kCop1CompareEq = 50,
    kCop1CompareLt = 52,
    kCop1CompareLe = 54
};

/** The function field of an MMI instruction, which names a family when it is MMI0 to MMI3. */
enum MmiFn : u32 {
    kMmiMadd = 0,
    kMmiMaddu = 1,
    kMmiPlzcw = 4,
    kMmi0 = 8,
    kMmi2 = 9,
    kMmiMfhi1 = 16,
    kMmiMthi1 = 17,
    kMmiMflo1 = 18,
    kMmiMtlo1 = 19,
    kMmiMult1 = 24,
    kMmiMultu1 = 25,
    kMmiDiv1 = 26,
    kMmiDivu1 = 27,
    kMmiMadd1 = 32,
    kMmiMaddu1 = 33,
    kMmi1 = 40,
    kMmi3 = 41,
    kMmiPmfhl = 48,
    kMmiPmthl = 49,
    kMmiPsllh = 52,
    kMmiPsrlh = 54,
    kMmiPsrah = 55,
    kMmiPsllw = 60,
    kMmiPsrlw = 62,
    kMmiPsraw = 63
};

/** The secondary opcode of an MMI0 to MMI3 instruction, which is its family times 32 plus its shift
 * field. */
enum MmiSub : u32 {
    kPaddw = 0,
    kPsubw = 1,
    kPcgtw = 2,
    kPmaxw = 3,
    kPaddh = 4,
    kPsubh = 5,
    kPcgth = 6,
    kPmaxh = 7,
    kPaddb = 8,
    kPsubb = 9,
    kPcgtb = 10,
    kPextlw = 18,
    kPpacw = 19,
    kPaddsh = 20,
    kPsubsh = 21,
    kPextlh = 22,
    kPpach = 23,
    kPaddsb = 24,
    kPsubsb = 25,
    kPextlb = 26,
    kPpacb = 27,
    kPabsw = 33,
    kPceqw = 34,
    kPminw = 35,
    kPabsh = 37,
    kPceqh = 38,
    kPminh = 39,
    kPceqb = 42,
    kPextuw = 50,
    kPadduh = 52,
    kPsubuh = 53,
    kPextuh = 54,
    kPaddub = 56,
    kPsubub = 57,
    kPextub = 58,
    kQfsrv = 59,
    kPmaddw = 64,
    kPmsubw = 68,
    kPmfhi = 72,
    kPmflo = 73,
    kPmultw = 76,
    kPcpyld = 78,
    kPand = 82,
    kPxor = 83,
    kPmulth = 92,
    kPmadduw = 96,
    kPmthi = 104,
    kPmtlo = 105,
    kPmultuw = 108,
    kPcpyud = 110,
    kPor = 114,
    kPnor = 115,
    kPcpyh = 123
};

/** The register field of a coprocessor 2 move or branch instruction. */
enum Cop2Move : u32 { kCop2Qmfc2 = 1, kCop2Cfc2 = 2, kCop2Qmtc2 = 5, kCop2Ctc2 = 6, kCop2Bc2 = 8 };

/** The function field of a coprocessor 2 instruction that is not an arithmetic one. */
enum Cop2Fn : u32 {
    kCop2IntFirst = 48,
    kCop2Iadd = 48,
    kCop2Isub = 49,
    kCop2Iaddi = 50,
    kCop2Iand = 52,
    kCop2Ior = 53,
    kCop2IntEnd = 56,
    kCop2Callms = 56,
    kCop2Callmsr = 57,
    kCop2Special = 60
};

/** The arithmetic operations of a coprocessor 2 instruction by their function number. */
enum VuOp : u32 {
    kVopSubBc = 4,
    kVopMaddBc = 8,
    kVopMsubBc = 12,
    kVopMaxBc = 16,
    kVopMinBc = 20,
    kVopMulBc = 24,
    kVopMulq = 28,
    kVopMaxi = 29,
    kVopMuli = 30,
    kVopMinii = 31,
    kVopAddq = 32,
    kVopMaddq = 33,
    kVopAddi = 34,
    kVopMaddi = 35,
    kVopSubq = 36,
    kVopMsubq = 37,
    kVopSubi = 38,
    kVopMsubi = 39,
    kVopAdd = 40,
    kVopMadd = 41,
    kVopMul = 42,
    kVopMax = 43,
    kVopSub = 44,
    kVopMsub = 45,
    kVopOpmsub = 46,
    kVopMini = 47
};

/** The coprocessor 2 operations that take the special numbering of the accumulator group. */
enum VuSpecialOp : u32 {
    kSopItof0 = 16,
    kSopFtoi0 = 20,
    kSopFtoi15 = 23,
    kSopAbs = 29,
    kSopClip = 31,
    kSopOpmula = 46,
    kSopNop = 47,
    kSopMove = 48,
    kSopMr32 = 49,
    kSopDiv = 56,
    kSopSqrt = 57,
    kSopRsqrt = 58,
    kSopWaitq = 59,
    kSopMtir = 60,
    kSopMfir = 61
};

// Instruction word layout, in bits.
constexpr u32 kOpShift = 26, kRsShift = 21, kRtShift = 16, kRdShift = 11, kSaShift = 6;
constexpr u32 kImmBits = 16, kWordBits = 32, kByteBits = 8;
constexpr u32 kRegMask = 31, kFuncMask = 63, kShift32Mask = 31, kShift64Mask = 63;
constexpr u32 kSyscallMask = 0xfffff, kJumpTargetMask = 0x3ffffff, kJumpRegionMask = 0xf0000000u;
constexpr u32 kVuCallMask = 32767;

// Addresses and program counter steps, in bytes.
constexpr u32 kPhysMask = 0x1fffffffu, kQuadOffsetMask = 15u;
constexpr u32 kInsnBytes = 4, kPairBytes = 8, kInsnAlignMask = 3;
constexpr u32 kRaReg = 31;
constexpr size_t kMessageBytes = 100;

// Wide register parts.
constexpr u64 kHighWordMask = 0xffffffff00000000ULL;
constexpr int kShuffleEvenLanes = 0x88;
constexpr int kMmiLaneHi1 = 3;

// REGIMM and the likely branch bit.
constexpr u32 kRegimmMtsab = 24, kRegimmMtsah = 25, kRegimmKindMask = 12, kRegimmLinkBit = 16;
constexpr u32 kLikelyBit = 16, kSaByteMask = 15, kSaHalfMask = 7;

// Coprocessor 0.
constexpr u32 kStatusEie = 0x10000u, kStatusErl = 4u, kStatusExl = 2u;

// Coprocessor 1.
constexpr u32 kFcr31Reg = 31, kFcr0Revision = 0x2e00;

// MMI shapes.
constexpr u32 kMmiBankBit = 32, kMmiGroupShift = 5, kMmiGroupStride = 32;
constexpr u32 kMmiSaPmsub = 4, kMmiSaPmult = 12;
constexpr int kMmiLowHalfMask32 = 65535, kMmiLowByteMask16 = 255;
constexpr size_t kQfsrvBytes = 32;

// Coprocessor 2 registers and fields.
constexpr u32 kViMask = 15, kViControlBase = 16, kViStatus = 16, kViMac = 17, kViClip = 18;
constexpr u32 kViI = 21, kViQ = 22, kViCmsar0 = 27;
constexpr u32 kCop2CoMin = 16, kSpecial2Step = 4, kBcMask = 3, kXyzLanes = 3, kLaneW = 3;
constexpr u32 kDestMask = 15u, kDestXBit = 8, kVecLanes = 4;
constexpr u32 kClipShift = 6, kClipMask = 0xffffff;
constexpr int kImm5Sign = 16, kImm5Range = 32;

/** The interpreter state of one guest call: its context, the fields of the current instruction and
 * the pending jump. */
struct Cpu {
    uint8_t *ram;
    R5900Context &c;
    PS2Runtime &rt;
    u32 w = 0, s = 0, t = 0, d = 0, h = 0, f = 0;
    u32 next = 0;
    /** The address of the last jump or native routine that moved the program counter, and zero
     * before the first one of this run. */
    u32 source = 0;
    bool delay = false, transfer = false;
    u64 reg(unsigned i) const {
        u64 v;
        std::memcpy(&v, &c.r[i], sizeof v);
        return v;
    }
    void put(unsigned i, u64 v) {
        if (i) {
            std::memcpy(&c.r[i], &v, sizeof v);
        }
    }
    void word(unsigned i, u32 v) {
        put(i, u64(i32(v)));
    }
    /** The guest address of the base register plus the signed immediate of the instruction. */
    u32 addr() const {
        return u32(reg(s)) + u32(i32(int16_t(w)));
    }
    [[noreturn]] void unsupported() {
        char msg[kMessageBytes];
        motech_text_message(msg, sizeof msg, "Unsupported R5900 instruction 0x%08x at 0x%08x", w,
                            c.pc);
        throw std::runtime_error(msg);
    }
    template <class T> T load(u32 a) {
        T v;
        const auto p = a & kPhysMask;
        if (p <= PS2_RAM_SIZE - sizeof(T)) [[likely]] {
            std::memcpy(&v, ram + p, sizeof v);
            return v;
        }
        if (p < PS2_RAM_SIZE) {
            rt.SignalException(&c, EXCEPTION_ADDRESS_ERROR);
        }
        if constexpr (sizeof(T) == kByteWidth) {
            return rt.Load8(ram, &c, a);
        }
        if constexpr (sizeof(T) == kHalfWidth) {
            return rt.Load16(ram, &c, a);
        }
        if constexpr (sizeof(T) == kWordWidth) {
            return rt.Load32(ram, &c, a);
        }
        if constexpr (sizeof(T) == kDoubleWidth) {
            return rt.Load64(ram, &c, a);
        }
        if constexpr (sizeof(T) == kQuadWidth) {
            return rt.Load128(ram, &c, a);
        }
    }
    template <class T> void store(u32 a, T v) {
        const auto p = a & kPhysMask;
        if (p <= PS2_RAM_SIZE - sizeof(T)) [[likely]] {
            std::memcpy(ram + p, &v, sizeof v);
            return;
        }
        if (p < PS2_RAM_SIZE) {
            rt.SignalException(&c, EXCEPTION_ADDRESS_ERROR);
        }
        if constexpr (sizeof(T) == kByteWidth) {
            rt.Store8(ram, &c, a, v);
        }
        if constexpr (sizeof(T) == kHalfWidth) {
            rt.Store16(ram, &c, a, v);
        }
        if constexpr (sizeof(T) == kWordWidth) {
            rt.Store32(ram, &c, a, v);
        }
        if constexpr (sizeof(T) == kDoubleWidth) {
            rt.Store64(ram, &c, a, v);
        }
        if constexpr (sizeof(T) == kQuadWidth) {
            rt.Store128(ram, &c, a, v);
        }
    }
    // Left transfers the high part of the register to the low part of the aligned word.
    template <class T> void merge(u32 a, bool left, bool write) {
        constexpr unsigned mask = sizeof(T) - 1;
        unsigned shift = kByteBits * (left ? mask - (a & mask) : a & mask);
        a &= ~mask;
        T mem = load<T>(a), r = T(reg(t)), ones = ~T(0);
        if (write) {
            store<T>(a, left ? (mem & ~(ones >> shift)) | (r >> shift)
                             : (mem & ~(ones << shift)) | (r << shift));
        } else {
            T v = left ? (r & ~(ones << shift)) | (mem << shift)
                       : (r & ~(ones >> shift)) | (mem >> shift);
            if constexpr (sizeof(T) == kWordWidth) {
                word(t, v);
            } else {
                put(t, v);
            }
        }
    }
    void branch(bool take, bool likely = false) {
        if (!take && likely) {
            next = c.pc + kPairBytes;
            return;
        }
        delay = true;
        next = take ? c.pc + kInsnBytes + u32(i32(kInsnBytes) * int16_t(w)) : c.pc + kPairBytes;
    }
    void jump(u32 target, unsigned link) {
        if (link) {
            word(link, c.pc + kPairBytes);
        }
        delay = transfer = true;
        next = target;
    }
    void product(bool bank, bool uns, bool add, bool divide) {
        auto &lo = bank ? c.lo1 : c.lo;
        auto &hi = bank ? c.hi1 : c.hi;
        u32 a = u32(reg(s)), b = u32(reg(t));
        if (divide) {
            if (!b) {
                lo = !uns && i32(a) < 0 ? 1 : ~u64(0);
                hi = u64(i32(a));
            } else if (uns) {
                lo = u64(i32(a / b));
                hi = u64(i32(a % b));
            } else {
                lo = u64(i32(i64(i32(a)) / i32(b)));
                hi = u64(i32(i64(i32(a)) % i32(b)));
            }
            return;
        }
        u64 p = uns ? u64(a) * b : u64(i64(i32(a)) * i32(b));
        if (add) {
            p += (hi << kWordBits) | u32(lo);
        }
        hi = u64(i32(p >> kWordBits));
        lo = u64(i32(p));
        put(d, lo);
    }
    void special(u64 a, u64 b) {
        switch (f) {
        case kFnSll:
            word(d, u32(b) << h);
            break;
        case kFnSrl:
            word(d, u32(b) >> h);
            break;
        case kFnSra:
            word(d, u32(i32(b) >> h));
            break;
        case kFnSllv:
            word(d, u32(b) << (a & kShift32Mask));
            break;
        case kFnSrlv:
            word(d, u32(b) >> (a & kShift32Mask));
            break;
        case kFnSrav:
            word(d, u32(i32(b) >> (a & kShift32Mask)));
            break;
        case kFnJr:
        case kFnJalr:
            jump(u32(a), f == kFnJalr ? d : 0);
            break;
        case kFnMovz:
        case kFnMovn:
            if (bool(b) == (f == kFnMovn)) {
                put(d, a);
            }
            break;
        case kFnSyscall:
            // A thread that waits inside the trap is saved with the place it goes on at.
            c.pc = next;
            rt.handleSyscall(ram, &c, (w >> kSaShift) & kSyscallMask);
            break;
        case kFnBreak:
            rt.handleBreak(ram, &c);
            break;
        case kFnSync:
            break; // sync on a single EE
        case kFnMfhi:
            put(d, c.hi);
            break;
        case kFnMthi:
            c.hi = a;
            break;
        case kFnMflo:
            put(d, c.lo);
            break;
        case kFnMtlo:
            c.lo = a;
            break;
        case kFnDsllv:
            put(d, b << (a & kShift64Mask));
            break;
        case kFnDsrlv:
            put(d, b >> (a & kShift64Mask));
            break;
        case kFnDsrav:
            put(d, u64(i64(b) >> (a & kShift64Mask)));
            break;
        case kFnMult:
        case kFnMultu:
        case kFnDiv:
        case kFnDivu:
            product(false, f & 1, false, f & 2);
            break;
        case kFnAdd:
        case kFnAddu:
            word(d, u32(a + b));
            break;
        case kFnSub:
        case kFnSubu:
            word(d, u32(a - b));
            break;
        case kFnAnd:
            put(d, a & b);
            break;
        case kFnOr:
            put(d, a | b);
            break;
        case kFnXor:
            put(d, a ^ b);
            break;
        case kFnNor:
            put(d, ~(a | b));
            break;
        case kFnMfsa:
            put(d, c.sa);
            break;
        case kFnMtsa:
            c.sa = u32(a);
            break;
        case kFnSlt:
            put(d, i64(a) < i64(b));
            break;
        case kFnSltu:
            put(d, a < b);
            break;
        case kFnDadd:
        case kFnDaddu:
            put(d, a + b);
            break;
        case kFnDsub:
        case kFnDsubu:
            put(d, a - b);
            break;
        case kFnTge:
        case kFnTgeu:
        case kFnTlt:
        case kFnTltu:
        case kFnTeq:
        case kFnTne:
            if (trapTaken(a, b)) {
                rt.SignalException(&c, EXCEPTION_TRAP);
            }
            break;
        case kFnDsll:
        case kFnDsll32:
            put(d, b << shift64());
            break;
        case kFnDsrl:
        case kFnDsrl32:
            put(d, b >> shift64());
            break;
        case kFnDsra:
        case kFnDsra32:
            put(d, u64(i64(b) >> shift64()));
            break;
        default:
            unsupported();
        }
    }
    /** Tells whether the conditional trap of the current instruction fires. */
    bool trapTaken(u64 a, u64 b) const {
        switch (f) {
        case kFnTge:
            return i64(a) >= i64(b);
        case kFnTgeu:
            return a >= b;
        case kFnTlt:
            return i64(a) < i64(b);
        case kFnTltu:
            return a < b;
        case kFnTeq:
            return a == b;
        default:
            return a != b;
        }
    }
    /** The doubleword shift amount, with the 32 variants adding a word. */
    u32 shift64() const {
        return h + (f >= kFnDsll32 ? kWordBits : 0);
    }
    /** Returns from an exception, to the error or the normal exception program counter. */
    void eret() {
        bool err = c.cop0_status & kStatusErl;
        next = err ? c.cop0_errorepc : c.cop0_epc;
        c.cop0_status &= ~(err ? kStatusErl : kStatusExl);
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
        if (s == kCop0Mfc0 && regs[d]) {
            word(t, *regs[d]);
        } else if (s == kCop0Mtc0 && regs[d]) {
            *regs[d] = u32(reg(t));
        } else if (s == kCop0Co && f == kCop0Ei) {
            c.cop0_status |= kStatusEie;
        } else if (s == kCop0Co && f == kCop0Di) {
            c.cop0_status &= ~kStatusEie;
        } else if (s == kCop0Co && f == kCop0Eret) {
            eret();
        } else if (s == kCop0Bc0) {
            branch(!(t & 1), t & 2);
        } else {
            unsupported();
        }
    }
    /** The register word of a float register, which the guest holds bit for bit. */
    static u32 bits(float x) {
        return std::bit_cast<u32>(x);
    }
    /** Stores a register word into a float register. */
    static void set(float &to, u32 word) {
        to = std::bit_cast<float>(word);
    }
    void cop1() {
        constexpr u32 condition = 1 << 23;
        const u32 x = bits(c.f[d]), y = bits(c.f[t]), acc = bits(c.f_acc);
        auto &z = c.f[h];
        switch (s) {
        case kCop1Mfc1:
            word(t, x);
            return;
        case kCop1Cfc1:
            word(t, d == kFcr31Reg ? c.fcr31 : kFcr0Revision);
            return;
        case kCop1Mtc1:
            c.f[d] = std::bit_cast<float>(u32(reg(t)));
            return;
        case kCop1Ctc1:
            if (d == kFcr31Reg) {
                c.fcr31 = u32(reg(t));
            }
            return;
        case kCop1Bc1:
            branch(bool(c.fcr31 & condition) == bool(t & 1), t & 2);
            return;
        case kCop1Word:
            if (f != kCop1CvtS) {
                unsupported();
            }
            set(z, ps2fp::itof(x, 0));
            return;
        case kCop1Single:
            break;
        default:
            unsupported();
        }
        switch (f) {
        case kCop1Add:
            set(z, ps2fp::add(x, y));
            break;
        case kCop1Sub:
            set(z, ps2fp::sub(x, y));
            break;
        case kCop1Mul:
            set(z, ps2fp::mul(x, y));
            break;
        case kCop1Div:
            set(z, ps2fp::div(x, y));
            break;
        case kCop1Sqrt:
            set(z, ps2fp::sqrt(y));
            break;
        case kCop1Abs:
            set(z, x & ps2fp::kMagnitude);
            break;
        case kCop1Mov:
            set(z, x);
            break;
        case kCop1Neg:
            set(z, x ^ ps2fp::kSign);
            break;
        case kCop1Rsqrt:
            set(z, ps2fp::rsqrt(x, y));
            break;
        case kCop1Adda:
            set(c.f_acc, ps2fp::add(x, y));
            break;
        case kCop1Suba:
            set(c.f_acc, ps2fp::sub(x, y));
            break;
        case kCop1Mula:
            set(c.f_acc, ps2fp::mul(x, y));
            break;
        case kCop1Madd:
            set(z, ps2fp::madd(acc, x, y));
            break;
        case kCop1Msub:
            set(z, ps2fp::msub(acc, x, y));
            break;
        case kCop1Madda:
            set(c.f_acc, ps2fp::madd(acc, x, y));
            break;
        case kCop1Msuba:
            set(c.f_acc, ps2fp::msub(acc, x, y));
            break;
        case kCop1CvtW:
            set(z, ps2fp::ftoi(x, 0));
            break;
        case kCop1Max:
            set(z, ps2fp::max(x, y));
            break;
        case kCop1Min:
            set(z, ps2fp::min(x, y));
            break;
        case kCop1CompareFalse:
        case kCop1CompareEq:
        case kCop1CompareLt:
        case kCop1CompareLe: {
            c.fcr31 = (c.fcr31 & ~condition) | (fpCompare(x, y) ? condition : 0);
            break;
        }
        default:
            unsupported();
        }
    }
    /** Evaluates the compare of the current COP1 instruction. The false compare never holds. */
    bool fpCompare(u32 x, u32 y) const {
        switch (f) {
        case kCop1CompareEq:
            return ps2fp::equal(x, y);
        case kCop1CompareLt:
            return ps2fp::less(x, y);
        case kCop1CompareLe:
            return !ps2fp::less(y, x);
        default:
            return false;
        }
    }
    /** Counts the leading sign bits of both words of the source into the destination words. */
    void plzcw() {
        auto &z = c.r[d];
        for (u32 i = 0; i < 2; i++) {
            u32 v = u32(reg(s) >> (kWordBits * i));
            auto n = std::countl_zero(i32(v) < 0 ? ~v : v) - 1;
            z = i ? _mm_insert_epi32(z, n, 1) : _mm_insert_epi32(z, n, 0);
        }
    }
    /** Moves the HI and LO pairs into the destination, as words or as their high words. */
    void pmfhl() {
        auto &z = c.r[d];
        if (h == 0) {
            z = _mm_set_epi32(lane(c.hi1), lane(c.lo1), lane(c.hi), lane(c.lo));
        } else if (h == 1) {
            z = _mm_set_epi32(lane(c.hi1 >> kWordBits), lane(c.lo1 >> kWordBits),
                              lane(c.hi >> kWordBits), lane(c.lo >> kWordBits));
        } else {
            unsupported();
        }
    }
    /** Moves the source words into the HI and LO pairs. PMTHL.LW leaves odd words intact. */
    void pmthl() {
        auto a = c.r[s];
        if (h != 0) {
            unsupported();
        }
        auto replace = [](u64 &lane, u32 value) { lane = (lane & kHighWordMask) | value; };
        replace(c.lo, u32(_mm_extract_epi32(a, 0)));
        replace(c.hi, u32(_mm_extract_epi32(a, 1)));
        replace(c.lo1, u32(_mm_extract_epi32(a, 2)));
        replace(c.hi1, u32(_mm_extract_epi32(a, kMmiLaneHi1)));
    }
    /** Multiplies the words of two quads, optionally adds or subtracts HI and LO, and stores them.
     */
    void pmultw(Quad a, Quad b) {
        auto &z = c.r[d];
        bool uns = f == kMmi3;
        z = uns ? _mm_mul_epu32(a, b) : _mm_mul_epi32(a, b);
        if (h != kMmiSaPmult) {
            auto acc = _mm_set_epi32(lane(c.hi1), lane(c.lo1), lane(c.hi), lane(c.lo));
            z = h == kMmiSaPmsub ? _mm_sub_epi64(acc, z) : _mm_add_epi64(acc, z);
        }
        c.lo = u64(i32(_mm_extract_epi32(z, 0)));
        c.hi = u64(i32(_mm_extract_epi32(z, 1)));
        c.lo1 = u64(i32(_mm_extract_epi32(z, 2)));
        c.hi1 = u64(i32(_mm_extract_epi32(z, kMmiLaneHi1)));
    }
    void mmi() {
        auto a = c.r[s], b = c.r[t];
        auto &z = c.r[d];
        switch (f) {
        case kMmiMadd:
        case kMmiMaddu:
        case kMmiMadd1:
        case kMmiMaddu1:
            product(f & kMmiBankBit, f & 1, true, false);
            return;
        case kMmiPlzcw:
            plzcw();
            return;
        case kMmiMfhi1:
            put(d, c.hi1);
            return;
        case kMmiMthi1:
            c.hi1 = reg(s);
            return;
        case kMmiMflo1:
            put(d, c.lo1);
            return;
        case kMmiMtlo1:
            c.lo1 = reg(s);
            return;
        case kMmiMult1:
        case kMmiMultu1:
        case kMmiDiv1:
        case kMmiDivu1:
            product(true, f & 1, false, f & 2);
            return;
        case kMmiPmfhl:
            pmfhl();
            return;
        case kMmiPmthl:
            pmthl();
            return;
        case kMmiPsllh:
            z = _mm_sll_epi16(b, _mm_cvtsi32_si128(int(h)));
            return;
        case kMmiPsrlh:
            z = _mm_srl_epi16(b, _mm_cvtsi32_si128(int(h)));
            return;
        case kMmiPsrah:
            z = _mm_sra_epi16(b, _mm_cvtsi32_si128(int(h)));
            return;
        case kMmiPsllw:
            z = _mm_sll_epi32(b, _mm_cvtsi32_si128(int(h)));
            return;
        case kMmiPsrlw:
            z = _mm_srl_epi32(b, _mm_cvtsi32_si128(int(h)));
            return;
        case kMmiPsraw:
            z = _mm_sra_epi32(b, _mm_cvtsi32_si128(int(h)));
            return;
        case kMmi0:
        case kMmi1:
        case kMmi2:
        case kMmi3:
            break;
        default:
            unsupported();
        }
        // MMI0 through MMI3 share the shift field as a secondary opcode.
        switch (((f & 1) * 2 + (f >> kMmiGroupShift)) * kMmiGroupStride + h) {
        case kPaddw:
            z = _mm_add_epi32(a, b);
            break;
        case kPsubw:
            z = _mm_sub_epi32(a, b);
            break;
        case kPcgtw:
            z = _mm_cmpgt_epi32(a, b);
            break;
        case kPmaxw:
            z = _mm_max_epi32(a, b);
            break;
        case kPaddh:
            z = _mm_add_epi16(a, b);
            break;
        case kPsubh:
            z = _mm_sub_epi16(a, b);
            break;
        case kPcgth:
            z = _mm_cmpgt_epi16(a, b);
            break;
        case kPmaxh:
            z = _mm_max_epi16(a, b);
            break;
        case kPaddb:
            z = _mm_add_epi8(a, b);
            break;
        case kPsubb:
            z = _mm_sub_epi8(a, b);
            break;
        case kPcgtb:
            z = _mm_cmpgt_epi8(a, b);
            break;
        case kPextlw:
            z = _mm_unpacklo_epi32(b, a);
            break;
        case kPpacw:
            z = _mm_castps_si128(
                _mm_shuffle_ps(_mm_castsi128_ps(b), _mm_castsi128_ps(a), kShuffleEvenLanes));
            break;
        case kPaddsh:
            z = _mm_adds_epi16(a, b);
            break;
        case kPsubsh:
            z = _mm_subs_epi16(a, b);
            break;
        case kPextlh:
            z = _mm_unpacklo_epi16(b, a);
            break;
        case kPpach:
            z = _mm_packus_epi32(_mm_and_si128(b, _mm_set1_epi32(kMmiLowHalfMask32)),
                                 _mm_and_si128(a, _mm_set1_epi32(kMmiLowHalfMask32)));
            break;
        case kPaddsb:
            z = _mm_adds_epi8(a, b);
            break;
        case kPsubsb:
            z = _mm_subs_epi8(a, b);
            break;
        case kPextlb:
            z = _mm_unpacklo_epi8(b, a);
            break;
        case kPpacb:
            z = _mm_packus_epi16(_mm_and_si128(b, _mm_set1_epi16(kMmiLowByteMask16)),
                                 _mm_and_si128(a, _mm_set1_epi16(kMmiLowByteMask16)));
            break;
        case kPabsw:
            z = _mm_abs_epi32(b);
            break;
        case kPceqw:
            z = _mm_cmpeq_epi32(a, b);
            break;
        case kPminw:
            z = _mm_min_epi32(a, b);
            break;
        case kPabsh:
            z = _mm_abs_epi16(b);
            break;
        case kPceqh:
            z = _mm_cmpeq_epi16(a, b);
            break;
        case kPminh:
            z = _mm_min_epi16(a, b);
            break;
        case kPceqb:
            z = _mm_cmpeq_epi8(a, b);
            break;
        case kPextuw:
            z = _mm_unpackhi_epi32(b, a);
            break;
        case kPadduh:
            z = _mm_adds_epu16(a, b);
            break;
        case kPsubuh:
            z = _mm_subs_epu16(a, b);
            break;
        case kPextuh:
            z = _mm_unpackhi_epi16(b, a);
            break;
        case kPaddub:
            z = _mm_adds_epu8(a, b);
            break;
        case kPsubub:
            z = _mm_subs_epu8(a, b);
            break;
        case kPextub:
            z = _mm_unpackhi_epi8(b, a);
            break;
        case kQfsrv: {
            uint8_t bytes[kQfsrvBytes];
            std::memcpy(bytes, &b, kQuadWidth);
            std::memcpy(bytes + kQuadWidth, &a, kQuadWidth);
            std::memcpy(&z, bytes + (c.sa & kQuadOffsetMask), kQuadWidth);
            break;
        }
        case kPmaddw:
        case kPmsubw:
        case kPmultw:
        case kPmadduw:
        case kPmultuw:
            pmultw(a, b);
            break;
        case kPmfhi:
            z = _mm_set_epi64x(lane64(c.hi1), lane64(c.hi));
            break;
        case kPmflo:
            z = _mm_set_epi64x(lane64(c.lo1), lane64(c.lo));
            break;
        case kPcpyld:
            z = _mm_unpacklo_epi64(b, a);
            break;
        case kPand:
            z = _mm_and_si128(a, b);
            break;
        case kPxor:
            z = _mm_xor_si128(a, b);
            break;
        case kPmulth: { // PMULTH stores all eight signed products across LO and HI.
            auto low = _mm_mullo_epi16(a, b), high = _mm_mulhi_epi16(a, b);
            auto first = _mm_unpacklo_epi16(low, high), second = _mm_unpackhi_epi16(low, high);
            c.lo = u64(_mm_cvtsi128_si64(first));
            c.hi = u64(_mm_extract_epi64(first, 1));
            c.lo1 = u64(_mm_cvtsi128_si64(second));
            c.hi1 = u64(_mm_extract_epi64(second, 1));
            z = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(first), _mm_castsi128_ps(second),
                                                kShuffleEvenLanes));
            break;
        }
        case kPmthi:
            c.hi = reg(s);
            c.hi1 = u64(_mm_extract_epi64(a, 1));
            break;
        case kPmtlo:
            c.lo = reg(s);
            c.lo1 = u64(_mm_extract_epi64(a, 1));
            break;
        case kPcpyud:
            z = _mm_unpackhi_epi64(a, b);
            break;
        case kPor:
            z = _mm_or_si128(a, b);
            break;
        case kPnor:
            z = _mm_xor_si128(_mm_or_si128(a, b), _mm_set1_epi32(-1));
            break;
        case kPcpyh:
            z = _mm_shufflehi_epi16(_mm_shufflelo_epi16(b, 0), 0);
            break;
        default:
            unsupported();
        }
    }
    /** One COP2 macro or special instruction with its decoded operands. */
    struct VuOp {
        bool acc, special;
        unsigned op, dest, mask;
        __m128 x, y;
    };
    /** Reads a COP2 control register for CFC2. */
    u32 cop2ControlRead() const {
        if (d < kViControlBase) {
            return c.vi[d];
        }
        switch (d) {
        case kViStatus:
            return c.vu0_status;
        case kViMac:
            return c.vu0_mac_flags;
        case kViClip:
            return c.vu0_clip_flags;
        case kViQ:
            return std::bit_cast<u32>(c.vu0_q);
        default:
            return c.cop2_ccr[d];
        }
    }
    /** Writes a COP2 control register for CTC2, mirroring the registers the unit reads. */
    void cop2ControlWrite() {
        if (d && d < kViControlBase) {
            c.vi[d] = uint16_t(reg(t));
            return;
        }
        if (d < kViControlBase) {
            return;
        }
        c.cop2_ccr[d] = u32(reg(t));
        switch (d) {
        case kViStatus:
            c.vu0_status = uint16_t(reg(t));
            break;
        case kViClip:
            c.vu0_clip_flags = u32(reg(t));
            break;
        case kViI:
            c.vu0_i = std::bit_cast<float>(u32(reg(t)));
            break;
        case kViQ:
            c.vu0_q = std::bit_cast<float>(u32(reg(t)));
            break;
        default:
            break;
        }
    }
    /** Runs the register moves and the branch of COP2. */
    void cop2Transfer() {
        auto &v = c.vu0_vf;
        switch (s) {
        case kCop2Qmfc2:
            if (t) {
                c.r[t] = _mm_castps_si128(v[d]);
            }
            return;
        case kCop2Cfc2:
            word(t, cop2ControlRead());
            return;
        case kCop2Qmtc2:
            if (d) {
                v[d] = _mm_castsi128_ps(c.r[t]);
            }
            return;
        case kCop2Ctc2:
            cop2ControlWrite();
            return;
        case kCop2Bc2:
            branch(!(t & 1), t & 2);
            return;
        default:
            unsupported();
        }
    }
    /** Runs the integer register arithmetic of COP2. */
    void cop2Integer() {
        auto a = c.vi[d & kViMask], b = c.vi[t & kViMask];
        auto &out = c.vi[(f == kCop2Iaddi ? t : h) & kViMask];
        switch (f) {
        case kCop2Iadd:
            out = a + b;
            break;
        case kCop2Isub:
            out = a - b;
            break;
        case kCop2Iaddi:
            out = uint16_t(a + int(h) - (h & kImm5Sign ? kImm5Range : 0));
            break;
        case kCop2Iand:
            out = a & b;
            break;
        case kCop2Ior:
            out = a | b;
            break;
        default:
            unsupported();
        }
        c.vi[0] = 0;
    }
    /** Decodes the macro or special form of a COP2 arithmetic instruction. */
    VuOp cop2Decode() const {
        VuOp o;
        o.acc = f >= kCop2Special;
        o.special = o.acc;
        o.op = o.acc ? kSpecial2Step * h + (f & kBcMask) : f;
        o.x = c.vu0_vf[d];
        o.y = c.vu0_vf[t];
        o.dest = h;
        o.mask = s & kDestMask;
        return o;
    }
    /** Runs the divide unit operations of the special group. */
    void cop2Divide(const VuOp &o) {
        const u32 a = bits(o.x[s & kBcMask]), b = bits(o.y[(s >> 2) & kBcMask]);
        switch (o.op) {
        case kSopDiv:
            set(c.vu0_q, ps2fp::div(a, b));
            break;
        case kSopSqrt:
            set(c.vu0_q, ps2fp::sqrt(b));
            break;
        case kSopRsqrt:
            set(c.vu0_q, ps2fp::rsqrt(a, b));
            break;
        default:
            break;
        }
    }
    /** Builds the clipping flags of a point against the guard band and shifts them in. */
    void cop2Clip(const VuOp &o) {
        unsigned clip = 0;
        const u32 w_abs = bits(o.y[kLaneW]) & ps2fp::kMagnitude;
        for (u32 i = 0; i < kXyzLanes; i++) {
            if (ps2fp::less(w_abs, bits(o.x[i]))) {
                clip |= 1u << (2 * i);
            }
            if (ps2fp::less(bits(o.x[i]), w_abs | ps2fp::kSign)) {
                clip |= 2u << (2 * i);
            }
        }
        c.vu0_clip_flags = ((c.vu0_clip_flags << kClipShift) | clip) & kClipMask;
    }
    /** Runs the special operations that touch no vector register. Tells whether it ran one. */
    bool cop2Scalar(const VuOp &o) {
        if (o.op >= kSopDiv && o.op <= kSopWaitq) {
            cop2Divide(o);
            return true;
        }
        if (o.op == kSopMtir) {
            if (t & kViMask) {
                c.vi[t & kViMask] = uint16_t(std::bit_cast<u32>(o.x[s & kBcMask]));
            }
            return true;
        }
        if (o.op == kSopNop) {
            return true;
        }
        if (o.op == kSopClip) {
            cop2Clip(o);
            return true;
        }
        return false;
    }
    /** Tells whether a special operation stores into the register named by rt. */
    static bool cop2WritesRt(unsigned op) {
        const bool convert = op >= kSopItof0 && op <= kSopFtoi15;
        const bool transfer = op == kSopAbs || op == kSopMove || op == kSopMr32;
        return convert || transfer || op == kSopMfir;
    }
    /** Tells whether the operation is a vector add, subtract, multiply, maximum or minimum. */
    static bool cop2IsArithmetic(const VuOp &o) {
        if (!o.special) {
            return o.op <= kVopMini && o.op != kVopOpmsub;
        }
        const bool multiply = o.op >= kVopMulBc && o.op < kVopOpmsub && o.op != kSopAbs;
        return o.op < kVopMaxBc || multiply;
    }
    /** Tells whether the operation takes the Q register as its second operand. */
    static bool cop2UsesQ(unsigned op) {
        const bool product = op == kVopMulq || op == kVopMaddq || op == kVopMsubq;
        return product || op == kVopAddq || op == kVopSubq;
    }
    /** Picks the second operand of a vector operation: a broadcast lane, Q, I or the register. */
    __m128 cop2Operand(const VuOp &o) const {
        if (o.op < kVopMulq) {
            alignas(kQuadWidth) float yf[kVecLanes];
            _mm_store_ps(yf, o.y);
            return _mm_set1_ps(yf[o.op & kBcMask]);
        }
        if (o.op < kVopAdd) {
            return _mm_set1_ps(cop2UsesQ(o.op) ? c.vu0_q : c.vu0_i);
        }
        return o.y;
    }
    /** Tells whether the operation is one of three named ones. */
    static bool cop2IsOneOf(unsigned op, unsigned first, unsigned second, unsigned third) {
        return op == first || op == second || op == third;
    }
    /** Applies the arithmetic of a vector operation to one lane of its operands. */
    static u32 cop2Word(unsigned op, u32 x, u32 y, u32 acc) {
        if (op < kVopSubBc || cop2IsOneOf(op, kVopAddq, kVopAddi, kVopAdd)) {
            return ps2fp::add(x, y);
        }
        if (op < kVopMaddBc || cop2IsOneOf(op, kVopSubq, kVopSubi, kVopSub)) {
            return ps2fp::sub(x, y);
        }
        if (op < kVopMsubBc || cop2IsOneOf(op, kVopMaddq, kVopMaddi, kVopMadd)) {
            return ps2fp::madd(acc, x, y);
        }
        if (op < kVopMaxBc || cop2IsOneOf(op, kVopMsubq, kVopMsubi, kVopMsub)) {
            return ps2fp::msub(acc, x, y);
        }
        if (op < kVopMinBc || op == kVopMaxi || op == kVopMax) {
            return ps2fp::max(x, y);
        }
        if (op < kVopMulBc || op == kVopMinii || op == kVopMini) {
            return ps2fp::min(x, y);
        }
        return ps2fp::mul(x, y);
    }
    /** Applies the arithmetic of a vector operation to its operands. */
    __m128 cop2Arithmetic(const VuOp &o, __m128 vb) const {
        alignas(kQuadWidth) u32 x[kVecLanes], y[kVecLanes], acc[kVecLanes];
        _mm_store_si128(reinterpret_cast<__m128i *>(x), _mm_castps_si128(o.x));
        _mm_store_si128(reinterpret_cast<__m128i *>(y), _mm_castps_si128(vb));
        _mm_store_si128(reinterpret_cast<__m128i *>(acc), _mm_castps_si128(c.vu0_acc));
        for (unsigned i = 0; i < kVecLanes; i++) {
            x[i] = cop2Word(o.op, x[i], y[i], acc[i]);
        }
        return _mm_castsi128_ps(_mm_load_si128(reinterpret_cast<const __m128i *>(x)));
    }
    /** Merges a result into the old register value on the lanes the destination mask selects. */
    static __m128 cop2Merge(__m128 old, __m128 vres, unsigned mask) {
        alignas(16) static constexpr uint32_t kMask[16][4] = {
            {0u, 0u, 0u, 0u},   {0u, 0u, 0u, ~0u},   {0u, 0u, ~0u, 0u},   {0u, 0u, ~0u, ~0u},
            {0u, ~0u, 0u, 0u},  {0u, ~0u, 0u, ~0u},  {0u, ~0u, ~0u, 0u},  {0u, ~0u, ~0u, ~0u},
            {~0u, 0u, 0u, 0u},  {~0u, 0u, 0u, ~0u},  {~0u, 0u, ~0u, 0u},  {~0u, 0u, ~0u, ~0u},
            {~0u, ~0u, 0u, 0u}, {~0u, ~0u, 0u, ~0u}, {~0u, ~0u, ~0u, 0u}, {~0u, ~0u, ~0u, ~0u},
        };
        return mask == kDestMask
                   ? vres
                   : _mm_blendv_ps(old, vres,
                                   _mm_castsi128_ps(_mm_load_si128(
                                       reinterpret_cast<const __m128i *>(kMask[mask]))));
    }
    /** Runs a vector arithmetic operation into the accumulator or the destination register. */
    void cop2Vector(const VuOp &o) {
        const __m128 vres = cop2Arithmetic(o, cop2Operand(o));
        if (o.acc) {
            c.vu0_acc = cop2Merge(c.vu0_acc, vres, o.mask);
        } else if (o.dest) {
            c.vu0_vf[o.dest] = cop2Merge(c.vu0_vf[o.dest], vres, o.mask);
        }
    }
    /** Computes one lane of a conversion, move or outer product operation. */
    float cop2Lane(const VuOp &o, unsigned i) {
        const float a = o.x[i];
        if (o.special && o.op >= kSopItof0 && o.op <= kSopFtoi15) {
            constexpr int fraction[] = {0, 4, 12, 15};
            const int shift = fraction[o.op & kBcMask];
            return std::bit_cast<float>(o.op < kSopFtoi0 ? ps2fp::itof(bits(a), shift)
                                                         : ps2fp::ftoi(bits(a), shift));
        }
        if (o.special && o.op == kSopAbs) {
            return std::bit_cast<float>(bits(a) & ps2fp::kMagnitude);
        }
        if (o.op == kSopMove || o.op == kSopMr32) {
            return o.x[(i + (o.op == kSopMr32)) & kBcMask];
        }
        if (o.op == kSopMfir) {
            return std::bit_cast<float>(i32(int16_t(c.vi[d & kViMask])));
        }
        if (o.op == kSopOpmula) {
            const u32 x = bits(o.x[(i + 1) % kXyzLanes]), y = bits(o.y[(i + 2) % kXyzLanes]);
            return std::bit_cast<float>(o.acc ? ps2fp::mul(x, y)
                                              : ps2fp::msub(bits(c.vu0_acc[i]), x, y));
        }
        unsupported();
    }
    /** Runs a conversion, move or outer product operation on the selected lanes. */
    void cop2Lanes(const VuOp &o) {
        for (unsigned i = 0; i < kVecLanes; i++) {
            if (!(s & (kDestXBit >> i))) {
                continue;
            }
            const float value = cop2Lane(o, i);
            if (o.acc) {
                c.vu0_acc[i] = value;
            } else if (o.dest) {
                c.vu0_vf[o.dest][i] = value;
            }
        }
    }
    void cop2() {
        if (s < kCop2CoMin) {
            cop2Transfer();
            return;
        }
        if (f == kCop2Callms || f == kCop2Callmsr) {
            rt.executeVU0Microprogram(ram, &c,
                                      f == kCop2Callms ? ((w >> kSaShift) & kVuCallMask)
                                                       : c.cop2_ccr[kViCmsar0]);
            return;
        }
        if (f >= kCop2IntFirst && f < kCop2IntEnd) {
            cop2Integer();
            return;
        }
        VuOp o = cop2Decode();
        if (o.acc && cop2Scalar(o)) {
            return;
        }
        if (o.acc && cop2WritesRt(o.op)) {
            o.dest = t;
            o.acc = false;
        }
        if (!o.mask) {
            return;
        }
        if (cop2IsArithmetic(o)) {
            cop2Vector(o);
            return;
        }
        cop2Lanes(o);
    }
    /** Runs a REGIMM instruction: the shift amount moves and the conditional branches. */
    void regimm() {
        const u64 a = reg(s), imm = u64(i64(int16_t(w)));
        if (t == kRegimmMtsab) {
            c.sa = (a ^ imm) & kSaByteMask;
        } else if (t == kRegimmMtsah) {
            c.sa = ((a ^ imm) & kSaHalfMask) * 2;
        } else if ((t & kRegimmKindMask) == 0) {
            if (t & kRegimmLinkBit) {
                word(kRaReg, c.pc + kPairBytes);
                transfer = true;
            }
            branch((i64(a) >= 0) == bool(t & 1), t & 2);
        } else {
            unsupported();
        }
    }
    /** Loads an aligned quadword into a general register. */
    void lq() {
        const auto q = load<Quad>(addr() & ~kQuadOffsetMask);
        if (t) {
            c.r[t] = q;
        }
    }
    /** Loads an aligned quadword into a COP2 vector register. */
    void lqc2() {
        auto q = load<Quad>(addr() & ~kQuadOffsetMask);
        if (t) {
            c.vu0_vf[t] = _mm_castsi128_ps(q);
        }
    }
    void execute(u32 instruction) {
        w = instruction;
        ++c.insn_count;
        ++c.cop0_count;
        // SLL zero, zero, 0 is the architectural NOP, including in delay slots.
        if (!w) {
            return;
        }
        const u32 op = w >> kOpShift;
        s = (w >> kRsShift) & kRegMask;
        t = (w >> kRtShift) & kRegMask;
        if (op == kOpAddiu) {
            word(t, addr());
            return;
        }
        if (op == kOpLw) {
            word(t, load<u32>(addr()));
            return;
        }
        if (op == kOpSw) {
            store(addr(), u32(reg(t)));
            return;
        }
        d = (w >> kRdShift) & kRegMask;
        h = (w >> kSaShift) & kRegMask;
        f = w & kFuncMask;
        switch (op) {
        case kOpSpecial:
            special(reg(s), reg(t));
            break;
        case kOpRegimm:
            regimm();
            break;
        case kOpJ:
        case kOpJal:
            jump(((c.pc + kInsnBytes) & kJumpRegionMask) | ((w & kJumpTargetMask) << 2),
                 op == kOpJal ? kRaReg : 0);
            break;
        case kOpBeq:
        case kOpBeql:
            branch(reg(s) == reg(t), op & kLikelyBit);
            break;
        case kOpBne:
        case kOpBnel:
            branch(reg(s) != reg(t), op & kLikelyBit);
            break;
        case kOpBlez:
        case kOpBlezl:
            branch(i64(reg(s)) <= 0, op & kLikelyBit);
            break;
        case kOpBgtz:
        case kOpBgtzl:
            branch(i64(reg(s)) > 0, op & kLikelyBit);
            break;
        case kOpAddi:
            word(t, addr());
            break;
        case kOpSlti:
            put(t, i64(reg(s)) < i64(int16_t(w)));
            break;
        case kOpSltiu:
            put(t, reg(s) < u64(i64(int16_t(w))));
            break;
        case kOpAndi:
            put(t, reg(s) & uint16_t(w));
            break;
        case kOpOri:
            put(t, reg(s) | uint16_t(w));
            break;
        case kOpXori:
            put(t, reg(s) ^ uint16_t(w));
            break;
        case kOpLui:
            word(t, w << kImmBits);
            break;
        case kOpCop0:
            cop0();
            break;
        case kOpCop1:
            cop1();
            break;
        case kOpCop2:
            cop2();
            break;
        case kOpDaddi:
        case kOpDaddiu:
            put(t, reg(s) + u64(i64(int16_t(w))));
            break;
        case kOpLdl:
        case kOpLdr:
            merge<u64>(addr(), op == kOpLdl, false);
            break;
        case kOpMmi:
            mmi();
            if (!d) {
                c.r[0] = _mm_setzero_si128();
            }
            break;
        case kOpLq:
            lq();
            break;
        case kOpSq:
            store(addr() & ~kQuadOffsetMask, c.r[t]);
            break;
        case kOpLb:
            put(t, u64(i64(int8_t(load<uint8_t>(addr())))));
            break;
        case kOpLh:
            put(t, u64(i64(int16_t(load<uint16_t>(addr())))));
            break;
        case kOpLwl:
        case kOpLwr:
            merge<u32>(addr(), op == kOpLwl, false);
            break;
        case kOpLbu:
            put(t, load<uint8_t>(addr()));
            break;
        case kOpLhu:
            put(t, load<uint16_t>(addr()));
            break;
        case kOpLwu:
            put(t, load<u32>(addr()));
            break;
        case kOpSb:
            store(addr(), uint8_t(reg(t)));
            break;
        case kOpSh:
            store(addr(), uint16_t(reg(t)));
            break;
        case kOpSwl:
        case kOpSwr:
            merge<u32>(addr(), op == kOpSwl, true);
            break;
        case kOpSdl:
        case kOpSdr:
            merge<u64>(addr(), op == kOpSdl, true);
            break;
        case kOpCache:
        case kOpPref:
            break; // cache and prefetch
        case kOpLwc1:
            c.f[t] = std::bit_cast<float>(load<u32>(addr()));
            break;
        case kOpLqc2:
            lqc2();
            break;
        case kOpLd:
            put(t, load<u64>(addr()));
            break;
        case kOpSwc1:
            store(addr(), std::bit_cast<u32>(c.f[t]));
            break;
        case kOpSqc2:
            store(addr() & ~kQuadOffsetMask, _mm_castps_si128(c.vu0_vf[t]));
            break;
        case kOpSd:
            store(addr(), reg(t));
            break;
        default:
            unsupported();
        }
    }
    /** Stops the run on a program counter that left the program and names where it came from. */
    [[noreturn]] void jumpOutside() {
        u32 instruction = 0;
        if (source) {
            std::memcpy(&instruction, ram + (source & kPhysMask), sizeof instruction);
        }
        rt.jumpOutsideProgram(&c, source, instruction);
    }
    /** What the run loop does after it looks for a native routine at the program counter. */
    enum class Step { Execute, Again, Done };
    /** Finds the native routine for a physical address: a promoted one first, then the recompiled
     * one. An address with neither is outside the program and stops the run. */
    game_native_fn findNative(u32 physical, const game_native_fn *promote, u32 promote_count) {
        const u32 base = g_ps2RecompiledFunctionTableBase;
        if (physical < base || physical >= g_ps2RecompiledFunctionTableEnd) {
            jumpOutside();
        }
        const u32 slot = (physical - base) >> 2;
        game_native_fn fn = slot < promote_count ? promote[slot] : nullptr;
        if (!fn) {
            fn = g_ps2RecompiledFunctionTable[slot];
        }
        if (!fn) {
            jumpOutside();
        }
        return fn;
    }
    /** Hands the program counter to its native routine when there is one. */
    Step callNative(u32 pc, u32 physical, u32 resume, const game_native_fn *&promote,
                    u32 &promote_count) {
        const game_native_fn fn = findNative(physical, promote, promote_count);
        if (fn == r5900_interpret) {
            return Step::Execute;
        }
        rt.dispatchGuestBranch(ram, &c,
                               {pc, pc, uint32_t(reg(kRaReg)),
                                PS2Runtime::GuestBranchKind::DirectCall, "interpreter"});
        if (c.pc == resume) {
            return Step::Done;
        }
        source = pc;
        c.r[0] = _mm_setzero_si128();
        promote = game_promote_table(&promote_count);
        return Step::Again;
    }
    /** Runs the delay slot of a branch. Tells whether the guest returned to its caller. */
    bool runDelaySlot(u32 pc, u32 resume) {
        c.branch_pc = pc;
        c.in_delay_slot = true;
        c.pc = pc + kInsnBytes;
        execute(load<u32>(c.pc));
        c.in_delay_slot = false;
        if (transfer) {
            source = pc;
        }
        if (transfer && next == resume) {
            c.pc = next;
            return true;
        }
        if (next <= pc) {
            rt.interpretedPC = pc;
            c.pc = next;
            rt.eeCheckpointDue();
        }
        return false;
    }
    /** Runs until the guest reaches the resume address. Without lookup the first instruction runs
     * even where a native routine stands. */
    void run(u32 resume, bool lookup = true) {
        c.r[0] = _mm_setzero_si128();
        u32 promote_count = 0;
        const game_native_fn *promote = game_promote_table(&promote_count);
        while (!rt.stopRequested) {
            u32 pc = c.pc, physical = pc & kPhysMask;
            if ((pc & kInsnAlignMask) || physical >= PS2_RAM_SIZE) {
                jumpOutside();
            }
            if (lookup) {
                const Step step = callNative(pc, physical, resume, promote, promote_count);
                if (step == Step::Done) {
                    return;
                }
                if (step == Step::Again) {
                    continue;
                }
            }
            next = pc + kInsnBytes;
            delay = transfer = false;
            // The aligned main instruction is already checked above. A delay
            // slot can cross the end of RAM and still needs a mapped load.
            u32 instruction;
            std::memcpy(&instruction, ram + physical, sizeof instruction);
            execute(instruction);
            lookup = transfer;
            if (delay && runDelaySlot(pc, resume)) {
                return;
            }
            c.pc = next;
        }
    }
};
} // namespace

/** Runs the guest code at the context program counter until it returns to its caller or the runtime
 * stops. */
void r5900_interpret(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    Cpu{ram, *ctx, *rt}.run(getRegU32(ctx, kRaReg));
}

void r5900_interpret_body(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    Cpu{ram, *ctx, *rt}.run(getRegU32(ctx, kRaReg), false);
}

/** Goes on with a guest thread at the context program counter. A thread ends at address zero, which
 * is the return address it started with. */
void r5900_resume(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    ctx->in_delay_slot = false;
    Cpu{ram, *ctx, *rt}.run(0);
}
