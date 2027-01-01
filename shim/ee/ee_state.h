// SPDX-License-Identifier: GPL-3.0-or-later
// Machine state and constants of the EE shim shared by its source files.
#pragma once
#include "ee/guest.h"
#include "shim.h"
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace ee_state {
/** Counts and sizes of the machine state tables. */
inline constexpr int kTimerCount = 4;
inline constexpr int kChannelCount = 10;
inline constexpr int kRingSlots = 64;
inline constexpr uint32_t kRingMask = kRingSlots - 1;
inline constexpr size_t kLineBytes = 256;
inline constexpr size_t kNameBytes = 128;
inline constexpr size_t kMessageBytes = 96;
inline constexpr size_t kShortMessageBytes = 64;
inline constexpr size_t kJumpMessageBytes = 128;
inline constexpr size_t kMaxTraceWindows = 100000;

/** Widths and sizes of guest memory accesses and quad words. */
inline constexpr uint32_t kQuadBytes = 16;
inline constexpr uint32_t kHalfQuadBytes = 8;
inline constexpr int kMaxAccessBytes = 8;
inline constexpr int kWordBytes = 4;
inline constexpr uint32_t kByteMask = 0xFF;
inline constexpr uint32_t kHalfWordMask = 0xFFFF;
inline constexpr uint32_t kUpperHalfMask = 0xFFFF0000u;
inline constexpr unsigned kHalfWordShift = 16;
inline constexpr unsigned kInsnAlignMask = 3;
inline constexpr unsigned kInsnIndexShift = 2;

/** Defaults of the run: checkpoint limit, heap end, DMA enable word and the guest stack. */
inline constexpr uint64_t kDefaultCheckpointLimit = 50000000;
inline constexpr uint32_t kHeapEndDefault = 0x02000000;
inline constexpr uint32_t kHeapEndUnbounded = 0x01E00000;
inline constexpr uint32_t kDenablewReset = 0x1201;
inline constexpr uint32_t kMainStackTop = 0x01FFFFF0;
inline constexpr uint32_t kStackFrameBytes = 0x10;
inline constexpr uint32_t kNoSize = 0xFFFFFFFFu;

/** Scratchpad window, its mask and the high nibble that selects it. */
inline constexpr uint32_t kRegionShift = 28;
inline constexpr uint32_t kSprRegion = 7;
inline constexpr uint32_t kSprMask = 0x3FFF;
inline constexpr uint32_t kSprQuadMask = 0x3FF0;
inline constexpr uint32_t kSprFlag = 0x80000000u;

/** Register windows of the EE, as physical address ranges. */
inline constexpr uint32_t kTimerBase = 0x10000000;
inline constexpr uint32_t kTimerEnd = 0x10002000;
inline constexpr uint32_t kGifBase = 0x10003000;
inline constexpr uint32_t kGifEnd = 0x10003100;
inline constexpr uint32_t kGifCtrlAddr = 0x10003000;
inline constexpr uint32_t kGifModeAddr = 0x10003010;
inline constexpr uint32_t kGifStatAddr = 0x10003020;
inline constexpr uint32_t kVif0Base = 0x10003800;
inline constexpr uint32_t kVif1Base = 0x10003C00;
inline constexpr uint32_t kVifEnd = 0x10004000;
inline constexpr uint32_t kVifFifoBase = 0x10005000;
inline constexpr uint32_t kGifFifoBase = 0x10006000;
inline constexpr uint32_t kFifoEnd = 0x10007000;
inline constexpr uint32_t kFifoWindowBase = 0x10004000;
inline constexpr uint32_t kFifoWindowEnd = 0x10008000;
inline constexpr uint32_t kDmaBase = 0x10008000;
inline constexpr uint32_t kDmaEnd = 0x1000E000;
inline constexpr uint32_t kSerialAddr = 0x1000F180;
inline constexpr uint32_t kIntcStatAddr = 0x1000F000;
inline constexpr uint32_t kIntcMaskAddr = 0x1000F010;
inline constexpr uint32_t kDenablewAltAddr = 0x1000F520;
inline constexpr uint32_t kDenablewAddr = 0x1000F590;
inline constexpr uint32_t kVuBase = 0x11000000;
inline constexpr uint32_t kVu0End = 0x11008000;
inline constexpr uint32_t kVu1MicroBase = 0x11008000;
inline constexpr uint32_t kVu1DataBase = 0x1100C000;
inline constexpr uint32_t kVuEnd = 0x11010000;
inline constexpr uint32_t kGsPrivBase = 0x12000000;
inline constexpr uint32_t kGsPrivEnd = 0x12002000;

/** Global DMA registers, one word apart by sixteen bytes from the control register. */
inline constexpr uint32_t kDctrlAddr = 0x1000E000;
inline constexpr uint32_t kDstatAddr = 0x1000E010;
inline constexpr uint32_t kDpcrAddr = 0x1000E020;
inline constexpr uint32_t kDsqwcAddr = 0x1000E030;
inline constexpr uint32_t kDrbsrAddr = 0x1000E040;
inline constexpr uint32_t kDrborAddr = 0x1000E050;
inline constexpr uint32_t kDstadrAddr = 0x1000E060;

/** Timer and DMA channel register offsets inside their window. */
inline constexpr uint32_t kTimerIndexShift = 11;
inline constexpr uint32_t kTimerIndexMask = 3;
inline constexpr uint32_t kTimerRegMask = 0x7FF;
inline constexpr uint32_t kTimerFlagBits = 0xC00;
inline constexpr uint32_t kRegFirst = 0x00;
inline constexpr uint32_t kRegSecond = 0x10;
inline constexpr uint32_t kRegThird = 0x20;
inline constexpr uint32_t kRegFourth = 0x30;
inline constexpr uint32_t kRegFifth = 0x40;
inline constexpr uint32_t kRegSixth = 0x50;
inline constexpr uint32_t kRegSadr = 0x80;

/** Timer clock: bus clock in Hz, the divider shifts, and the HBLANK period in nanoseconds. */
inline constexpr uint64_t kBusClockHz = 147456000ull;
inline constexpr unsigned kClockShift16 = 4;
inline constexpr unsigned kClockShift256 = 8;
inline constexpr uint64_t kHblankNs = 63552;
inline constexpr uint32_t kTimerClockMask = 3;
inline constexpr uint32_t kTimerClock16 = 1;
inline constexpr uint32_t kTimerClock256 = 2;
inline constexpr uint32_t kTimerClockHblank = 3;
inline constexpr uint64_t kTimerCountMask = 0xFFFF;

/** Bits of CHCR and D_STAT, and the DMA tag fields. */
inline constexpr uint32_t kChcrStart = 0x100;
inline constexpr uint32_t kChcrTte = 0x40;
inline constexpr uint32_t kChcrTie = 0x80;
inline constexpr uint32_t kChcrModeShift = 2;
inline constexpr uint32_t kChcrModeMask = 3;
inline constexpr unsigned kDstatMaskShift = 16;
inline constexpr unsigned kTagIdShift = 28;
inline constexpr uint64_t kTagIdMask = 7;
inline constexpr unsigned kTagIrqShift = 31;
inline constexpr unsigned kTagAddrShift = 32;
inline constexpr int kMaxChainTags = 1000000;
inline constexpr int kAsrDepth = 2;
inline constexpr int kDmaVif0 = 0;
inline constexpr int kDmaVif1 = 1;
inline constexpr int kDmaGif = 2;
inline constexpr int kDmaFromSpr = 8;
inline constexpr int kDmaToSpr = 9;
inline constexpr int kGifPath3 = 3;
inline constexpr uint32_t kModeNormal = 0;
inline constexpr uint32_t kModeChain = 1;
inline constexpr int kMaxUnservedDmaLogs = 20;

/** The ids of a DMA source chain tag. */
enum DmaTagId : uint32_t {
    kTagRefe = 0,
    kTagCnt = 1,
    kTagNext = 2,
    kTagRef = 3,
    kTagRefs = 4,
    kTagCall = 5,
    kTagRet = 6
};

/** Where one DMA channel bank starts, how far apart its channels are and its first index. */
struct DmaBank {
    uint32_t base;
    unsigned shift;
    int first;
};

inline constexpr DmaBank kDmaBanks[] = {
    {0x10008000, 12, 0}, {0x1000B000, 10, 3}, {0x1000C000, 10, 5}, {0x1000D000, 10, 8}};
inline constexpr size_t kDmaBankCount = 4;

/** Guest register numbers and the stack argument slot of the MIPS calling convention. */
inline constexpr int kRegV1 = 3;
inline constexpr int kRegA0 = 4;
inline constexpr int kRegA1 = 5;
inline constexpr int kRegA2 = 6;
inline constexpr int kRegA3 = 7;
inline constexpr int kRegT0 = 8;
inline constexpr int kRegT1 = 9;
inline constexpr int kRegT2 = 10;
inline constexpr int kRegT3 = 11;
inline constexpr int kRegSp = 29;
inline constexpr int kRegRa = 31;

/** Syscall values: video output mode, DECI2 functions and the console setup bit fields. */
inline constexpr uint32_t kOmodePal = 3;
inline constexpr uint32_t kDeci2Open = 1;
inline constexpr uint32_t kDeci2Poll = 3;
inline constexpr uint32_t kDeci2Send = 6;
inline constexpr uint32_t kDeci2Print = 0x10;
inline constexpr uint32_t kDeci2HeaderBytes = 12;
inline constexpr uint32_t kOsdVersionShift = 13;
inline constexpr uint32_t kOsdLanguageShift = 16;
inline constexpr uint32_t kDeci2PollEvent = 4;

/** SIF RPC layout: the server slot of the client struct, server ids and the IOP heap. */
inline constexpr uint32_t kRpcServerOffset = 36;
inline constexpr uint32_t kRpcServerBase = 0x7000;
inline constexpr uint32_t kIopHeapStart = 0x00200000;
inline constexpr uint32_t kIopHeapAlign = 64;
inline constexpr uint32_t kSifDmatEntryBytes = 16;
inline constexpr uint32_t kSifDmatDstOffset = 4;
inline constexpr uint32_t kSifDmatSizeOffset = 8;
inline constexpr uint32_t kSifDmatEndOffset = 12;

/** Trace file written when a run stops. */
inline constexpr const char *kTraceFile = "trace-mmio.tsv";
/** Exit code of a run that stopped on a call or window the shim does not serve. */
inline constexpr int kExitBootMissing = 78;

inline std::map<int, std::string> g_sysnames; // number to name, from the census of the program

/** Count and first program counter of one register window access. */
struct Win {
    uint64_t n = 0;
    uint32_t first_pc = 0;
};
inline std::map<std::pair<uint32_t, int>, Win> g_win; // (address, width*2+write) to count
inline uint64_t g_checkpoints = 0;
inline uint32_t g_lastpc = 0;
inline uint64_t g_limit = kDefaultCheckpointLimit;
inline uint32_t g_heap_end = kHeapEndDefault;
inline std::map<uint32_t, uint64_t>
    g_regs; // a window register the shim has no meaning for keeps what was written
alignas(kQuadBytes) inline uint8_t g_spr[PS2Runtime::scratchpadSize];

/** State of one EE timer. */
struct Timer {
    uint64_t start = 0;
    uint32_t mode = 0, comp = 0;
};
inline Timer g_timers[kTimerCount];

/** Registers of one DMA channel. */
struct Chan {
    uint32_t chcr = 0, madr = 0, qwc = 0, tadr = 0, asr0 = 0, asr1 = 0, sadr = 0;
};
inline Chan g_ch[kChannelCount];
inline uint32_t g_dctrl = 0, g_dstat = 0, g_dpcr = 0, g_dsqwc = 0, g_drbsr = 0, g_drbor = 0,
                g_dstadr = 0, g_denablew = kDenablewReset;
inline uint32_t g_gif_ctrl = 0, g_gif_mode = 0;
/** The quad word that narrow stores into the GIF FIFO fill. */
struct GifFifo {
    uint8_t bytes[kQuadBytes] = {};
    uint32_t have = 0;
};
inline GifFifo g_gif_fifo;
/** The handler of the program for its debug port, and the argument of that handler. */
struct Deci2Port {
    uint32_t handler = 0, opt = 0;
};
inline Deci2Port g_deci2;
inline uint32_t g_iop_heap_top = kIopHeapStart;
inline uint32_t g_next_module = 1; // the id the next IOP module load answers
inline std::vector<uint32_t> g_rpc_ids;
inline FILE *g_calltrace = nullptr;
inline uint64_t g_calltrace_n = 0;
inline std::map<std::string, uint64_t> g_trapcount;
inline uint32_t g_ring[kRingSlots];
inline uint32_t g_ringi;

/** Tells whether an address lies in the half open range from lo to hi. */
inline bool in_range(uint32_t p, uint32_t lo, uint32_t hi) {
    return p >= lo && p < hi;
}

/** Tells whether an address names the scratchpad window. */
inline bool is_spr(uint32_t a) {
    return (a >> kRegionShift) == kSprRegion;
}

/** Cuts an access width to the eight bytes a register can hold. */
inline int access_bytes(int width) {
    return width > kMaxAccessBytes ? kMaxAccessBytes : width;
}

/** Returns the physical part of an EE address. */
inline uint32_t phys(uint32_t a) {
    return a & kGuestPhysMask;
}
/** Counts one access of a register window, leaving out the memories and FIFOs. */
inline void note(uint32_t a, int width, bool w, uint32_t pc) {
    uint32_t pp = phys(a);
    if (in_range(pp, kVuBase, kGsPrivBase) || is_spr(a) ||
        in_range(pp, kFifoWindowBase, kFifoWindowEnd)) {
        return; // memories and FIFOs, not registers
    }
    if (g_win.size() > kMaxTraceWindows) {
        return;
    }
    Win &x = g_win[{a, width * 2 + (w ? 1 : 0)}];
    if (!x.n++) {
        x.first_pc = pc;
    }
}

/** Remembers where the guest stood and stops the run for a call the shim does not serve. */
[[noreturn]] inline void missing(R5900Context *ctx, const std::string &what) {
    g_lastpc = ctx ? ctx->pc : 0;
    shim_missing(what);
}
} // namespace ee_state
