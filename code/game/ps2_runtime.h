/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The house's own header under the name the generated code includes. It holds the register context
 * and the small set of members the generated functions and the generator's macros header call. The
 * machine behind them is the shim (RECOMP.md, group three). Nothing here is copied from the third
 * party runtime: the member names are the ones the generator writes into its output. */
#ifndef PS2_RUNTIME_H
#define PS2_RUNTIME_H
#include <cstdint>
#include <cstring>
/* The 64 bit lane intrinsics the context uses exist only on 64 bit x86, so every other target takes
 * them from simde. */
#if defined(__aarch64__) || defined(__arm__)
#define DFS_ARM_TARGET
#endif
#if defined(DFS_ARM_TARGET) || defined(__i386__) || defined(_M_IX86)
#define SIMDE_ENABLE_NATIVE_ALIASES
#include <simde/x86/sse4.1.h>
#else
#include <immintrin.h>
#endif
#include "g_public.h"

#define PS2_RAM_SIZE (32u << 20)
#define PS2_RAM_MASK (PS2_RAM_SIZE - 1u)

/** Register file sizes and reset values of the R5900 context. */
constexpr int kGprCount = 32;
constexpr int kVu0VfCount = 32;
constexpr int kVu0ViCount = 16;
constexpr int kVu0ClipFlagCount = 4;
constexpr int kCop2CcrCount = 32;
constexpr int kFprCount = 32;
constexpr int kContextAlignBytes = 16;
constexpr uint32_t kCop0RandomResetValue = 47;
constexpr uint32_t kCop0StatusResetValue = 0x00010001;
constexpr uint32_t kPhysicalAddressMask = 0x1FFFFFFFu;
constexpr uint32_t kScratchpadSizeBytes = 0x4000;

/** The architectural register state of one emulated R5900 core and its VU0 and COP0 units. */
struct alignas(kContextAlignBytes) R5900Context {
    __m128i r[kGprCount];
    uint32_t pc;
    uint64_t insn_count;
    uint64_t hi, lo, hi1, lo1;
    uint32_t sa;
    __m128 vu0_vf[kVu0VfCount];
    uint16_t vi[kVu0ViCount];
    float vu0_q, vu0_p, vu0_i;
    __m128 vu0_r, vu0_acc;
    uint16_t vu0_status;
    uint32_t vu0_mac_flags, vu0_clip_flags, vu0_clip_flags2;
    uint32_t vu0_cmsar0, vu0_cmsar1, vu0_cmsar2, vu0_cmsar3;
    uint32_t vu0_vpu_stat, vu0_vpu_stat2, vu0_vpu_stat3, vu0_vpu_stat4;
    uint32_t vu0_tpc, vu0_tpc2, vu0_fbrst, vu0_fbrst2, vu0_fbrst3, vu0_fbrst4;
    uint32_t vu0_itop, vu0_top, vu0_info, vu0_xitop, vu0_pc;
    float vu0_cf[kVu0ClipFlagCount];
    uint32_t cop0_index, cop0_random, cop0_entrylo0, cop0_entrylo1, cop0_context, cop0_pagemask,
        cop0_wired;
    uint32_t cop0_badvaddr, cop0_count, cop0_entryhi, cop0_compare, cop0_status, cop0_cause,
        cop0_epc, cop0_prid;
    uint32_t cop0_config, cop0_badpaddr, cop0_debug, cop0_perf, cop0_taglo, cop0_taghi,
        cop0_errorepc;
    uint32_t llbit, lladdr;
    bool in_delay_slot;
    uint32_t branch_pc;
    uint32_t cop2_ccr[kCop2CcrCount];
    float f[kFprCount];
    float f_acc;
    uint32_t fcr31;
    R5900Context() {
        std::memset(this, 0, sizeof(*this));
        vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        vu0_q = 1.0f;
        cop0_random = kCop0RandomResetValue;
        cop0_status = kCop0StatusResetValue;
    }
};

/** Returns the low 32 bits of one general purpose register of the context. */
inline uint32_t getRegU32(const R5900Context *ctx, int reg) {
    return (uint32_t)_mm_cvtsi128_si32(ctx->r[reg]);
}

/** The exception kinds the generated code can raise through the runtime. */
enum PS2Exception {
    EXCEPTION_INTEGER_OVERFLOW,
    EXCEPTION_BREAK,
    EXCEPTION_SYSCALL,
    EXCEPTION_TRAP,
    EXCEPTION_ADDRESS_ERROR
};

/** The services the generated functions call: memory windows, branches, traps and counters. */
struct PS2Runtime {
    using RecompiledFunction = game_native_fn;
    enum class GuestBranchKind { DirectJump, DirectCall, IndirectJump, IndirectCall, Return };
    /* One branch between generated functions: the target address, the address of the branching
     * instruction, the address it falls through to, its kind and a name for the trace. */
    struct GuestBranch {
        uint32_t target;
        uint32_t source;
        uint32_t fall;
        GuestBranchKind kind;
        const char *name;
    };

    /* Group three: the windows. A load or store whose address is not plain main memory comes here.
     */
    static constexpr uint32_t scratchpadSize = kScratchpadSizeBytes;
    static uint8_t *scratchpad();
    static inline bool isSpecialAddress(uint32_t a) {
        uint32_t p = a & kPhysicalAddressMask; /* kuseg, kseg0 and kseg1 share one physical map */
        return p >= PS2_RAM_SIZE;
    }
    uint8_t Load8(uint8_t *rdram, R5900Context *ctx, uint32_t addr);
    uint16_t Load16(uint8_t *rdram, R5900Context *ctx, uint32_t addr);
    uint32_t Load32(uint8_t *rdram, R5900Context *ctx, uint32_t addr);
    uint64_t Load64(uint8_t *rdram, R5900Context *ctx, uint32_t addr);
    __m128i Load128(uint8_t *rdram, R5900Context *ctx, uint32_t addr);
    void Store8(uint8_t *rdram, R5900Context *ctx, uint32_t addr, uint8_t v);
    void Store16(uint8_t *rdram, R5900Context *ctx, uint32_t addr, uint16_t v);
    void Store32(uint8_t *rdram, R5900Context *ctx, uint32_t addr, uint32_t v);
    void Store64(uint8_t *rdram, R5900Context *ctx, uint32_t addr, uint64_t v);
    void Store128(uint8_t *rdram, R5900Context *ctx, uint32_t addr, __m128i v);

    /* Branches between generated functions go through the table of the generated
     * register_functions.cpp. */
    bool dispatchGuestBranch(uint8_t *rdram, R5900Context *ctx, const GuestBranch &branch);
    /* Group one: the trap instruction. */
    void handleSyscall(uint8_t *rdram, R5900Context *ctx, uint32_t encoded);
    void handleBreak(uint8_t *rdram, R5900Context *ctx);
    void SignalException(R5900Context *ctx, PS2Exception e);
    /** Stops the run on a program counter that left the program. The source is the address of the
     * jump or native routine that moved it there, and zero for the entry of a run. */
    [[noreturn]] void jumpOutsideProgram(R5900Context *ctx, uint32_t source, uint32_t instruction);
    bool eeCheckpointDue();
    void executeVU0Microprogram(uint8_t *rdram, R5900Context *ctx, uint32_t address);

    explicit PS2Runtime(const game_import_t &imports) : host(imports) {}
    const game_import_t &host;
    uint8_t *rdram = nullptr;
    bool stopRequested = false;
    int exitCode = 0;
    uint32_t interpretedPC = 0;
    uint64_t nativeCalls = 0;
    uint64_t guestCalls = 0;
    uint64_t syscalls = 0;
};

/** The generator writes this call into every store, and the shim may trace stores here. */
template <typename... A> static inline void ps2TraceGuestWrite(A &&...) {}

/* The table the generated code fills. */
extern PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[];
extern const uint32_t g_ps2RecompiledFunctionTableBase;
extern const uint32_t g_ps2RecompiledFunctionTableEnd;
extern const uint32_t g_ps2RecompiledFunctionTableSlotCount;
#endif
