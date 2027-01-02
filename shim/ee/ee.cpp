// SPDX-License-Identifier: GPL-3.0-or-later
// The shim, the EE machine. Main memory, the call table, the trap table of group one, the SIF
// overrides of group two and the register windows of group three (RECOMP.md): timers, DMA, INTC,
// GIF, VIF1, VU memory, GS. Headless. Every call or window the shim does not serve stops the run
// with exit 78 and the line "boot-missing: ...".
#include "client/snd_public.h"
#include "ee/ee_state.h"
#include "ee/guest_parts.h"
#include "g_oracle.h"
#include "gs/gs_state.h"
#include "iop/sound.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "shim.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_public.h"
#include "sys/sys_report.h"
#include "sys/sys_time.h"
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
extern "C" {
#include <motech/text.h>
}

extern PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[];

PS2Runtime *g_rt;
uint8_t *g_ram;

using namespace ee_state;

/** Returns the scratchpad memory of the machine. */
uint8_t *PS2Runtime::scratchpad() {
    return g_spr;
}

/** Records the name of a syscall number so a trap can be named. */
void shim_syscall(int n, const std::string &name) {
    g_sysnames[n] = name;
}

/** The radix of the syscall numbers in the name file. */
static constexpr int kDecimalBase = 10;

/** Reads a syscall number, white space and a name of at most kNameBytes - 1 characters from a line
 * of the name file. Tells whether the line holds both. */
static bool parse_syscall_line(const char *line, int &number, std::string &name) {
    char *end = nullptr;
    const int64_t value = std::strtol(line, &end, kDecimalBase);
    if (end == line || value < INT_MIN || value > INT_MAX) {
        return false;
    }
    while (std::isspace(static_cast<unsigned char>(*end))) {
        ++end;
    }
    size_t length = 0;
    while (end[length] && !std::isspace(static_cast<unsigned char>(end[length])) &&
           length < kNameBytes - 1) {
        ++length;
    }
    if (length == 0) {
        return false;
    }
    number = static_cast<int>(value);
    name.assign(end, length);
    return true;
}

/** Loads the number to name table of the syscalls from a tab separated file. */
void shim_load_names(const char *path) {
    FILE *f = std::fopen(path, "r");
    if (!f) {
        return;
    }
    char line[kLineBytes];
    while (std::fgets(line, sizeof line, f)) {
        int n = 0;
        std::string name;
        if (parse_syscall_line(line, n, name)) {
            g_sysnames[n] = name;
        }
    }
    const bool failed = std::ferror(f) != 0;
    if (std::fclose(f) != 0 || failed) {
        dfs_write_text(stderr, "cannot read %s\n", path);
    }
}

/** Writes the table of register window accesses to a tab separated file. */
void shim_dump_trace(const char *path) {
    FILE *f = std::fopen(path, "w");
    if (!f) {
        return;
    }
    dfs_write_text(f, "address\twidth\taccess\tcount\tfirst_pc\n");
    for (auto &kv : g_win) {
        dfs_write_text(f, "0x%08x\t%d\t%s\t%llu\t0x%08x\n", kv.first.first, kv.first.second >> 1,
                       (kv.first.second & 1) ? "w" : "r", (unsigned long long)kv.second.n,
                       kv.second.first_pc);
    }
    const bool failed = std::ferror(f) != 0;
    if (std::fclose(f) != 0 || failed) {
        dfs_write_text(stderr, "cannot write %s\n", path);
    }
}

/** Sets how many checkpoints a run may take before it stops. */
void shim_set_limit(unsigned long long n) {
    g_limit = n;
}

/** Opens the call trace file and sets how many calls it keeps. */
void shim_set_calltrace(const char *p, unsigned long long n) {
    g_calltrace = std::fopen(p, "w");
    g_calltrace_n = n;
}

/** Prints the state of the run: recent calls, trap counts and the device counters. */
void shim_report(FILE *f) {
    if (g_rt && g_rt->interpretedPC) {
        dfs_write_text(f, "interpreter: branch 0x%08x, %llu promoted calls\n", g_rt->interpretedPC,
                       (unsigned long long)g_rt->nativeCalls);
    }
    sound_log_state("report");
    dfs_write_text(f, "recent calls:");
    for (int i = 0; i < kRingSlots; ++i) {
        dfs_write_text(f, " %x", g_ring[(g_ringi + (uint32_t)i) & kRingMask]);
    }
    dfs_write_text(f, "\n");
    dfs_write_text(f, "traps:");
    for (auto &kv : g_trapcount) {
        dfs_write_text(f, " %s x%llu", kv.first.c_str(), (unsigned long long)kv.second);
    }
    dfs_write_text(f, "\n");
    gs_stats(f);
    vif_stats(f);
    vu1_report(f);
}

/** Stops the run with the boot-missing line, the access table and the state report. */
[[noreturn]] void shim_missing(const std::string &what) {
    const unsigned long long calls = g_rt ? (unsigned long long)g_rt->guestCalls : 0ull;
    const unsigned long long traps = g_rt ? (unsigned long long)g_rt->syscalls : 0ull;
    dfs_write_text(stderr, "boot-missing: %s (pc 0x%08x, %llu guest calls, %llu traps)\n",
                   what.c_str(), g_lastpc, calls, traps);
    shim_dump_trace(kTraceFile);
    shim_report(stderr);
    std::exit(kExitBootMissing);
}

/** Loads one byte of guest memory. */
uint8_t PS2Runtime::Load8(uint8_t *, R5900Context *c, uint32_t a) {
    return (uint8_t)host.mmio_read(a, 1, c);
}

/** Loads one half word of guest memory. */
uint16_t PS2Runtime::Load16(uint8_t *, R5900Context *c, uint32_t a) {
    return (uint16_t)host.mmio_read(a, 2, c);
}

/** Loads one word of guest memory. */
uint32_t PS2Runtime::Load32(uint8_t *, R5900Context *c, uint32_t a) {
    return (uint32_t)host.mmio_read(a, kWordBytes, c);
}

/** Loads one double word of guest memory. */
uint64_t PS2Runtime::Load64(uint8_t *, R5900Context *c, uint32_t a) {
    return host.mmio_read(a, kMaxAccessBytes, c);
}

/** Loads a quad word of guest memory, taking the upper half from the scratchpad when there. */
__m128i PS2Runtime::Load128(uint8_t *, R5900Context *c, uint32_t a) {
    uint64_t v[2] = {host.mmio_read(a, kMaxAccessBytes, c), 0};
    if (is_spr(a)) {
        std::memcpy(&v[1], g_spr + ((a & kSprMask) | kHalfQuadBytes), kHalfQuadBytes);
    }
    return _mm_set_epi64x((long long)v[1], (long long)v[0]);
}

/** Stores one byte to guest memory. */
void PS2Runtime::Store8(uint8_t *, R5900Context *c, uint32_t a, uint8_t v) {
    host.mmio_write(a, 1, v, c);
}

/** Stores one half word to guest memory. */
void PS2Runtime::Store16(uint8_t *, R5900Context *c, uint32_t a, uint16_t v) {
    host.mmio_write(a, 2, v, c);
}

/** Stores one word to guest memory. */
void PS2Runtime::Store32(uint8_t *, R5900Context *c, uint32_t a, uint32_t v) {
    host.mmio_write(a, kWordBytes, v, c);
}

/** Stores one double word to guest memory. */
void PS2Runtime::Store64(uint8_t *, R5900Context *c, uint32_t a, uint64_t v) {
    host.mmio_write(a, kMaxAccessBytes, v, c);
}

/** Stores a quad word to guest memory and remembers the program counter of the store. */
void PS2Runtime::Store128(uint8_t *, R5900Context *c, uint32_t a, __m128i v) {
    alignas(kQuadBytes) uint8_t b[kQuadBytes];
    _mm_store_si128((__m128i *)b, v);
    g_lastpc = c ? c->pc : 0;
    host.mmio_write128(a, b);
}

/** Returns the nanoseconds of guest work done so far, for pacing the frame loop. */
uint64_t shim_work_ns() {
    return dfs::sys::work_ns(g_checkpoints, g_rt ? g_rt->guestCalls : 0, vu1_get()->instructions);
}

/** Counts one checkpoint and stops the run when the limit is passed. */
bool PS2Runtime::eeCheckpointDue() {
    if (++g_checkpoints > g_limit) {
        dfs_write_text(
            stderr,
            "boot-limit: %llu checkpoints, %llu guest calls, %llu traps, last pc 0x%08x, "
            "%llu vsyncs\n",
            (unsigned long long)g_checkpoints, (unsigned long long)guestCalls,
            (unsigned long long)syscalls, g_lastpc, (unsigned long long)k_vblank_count());
        shim_dump_trace(kTraceFile);
        shim_report(stderr);
        std::exit(0);
    }
    k_checkpoint();
    return false;
}

namespace {
/** Tells whether a physical address is a word aligned entry of the function table. */
bool in_function_table(uint32_t t) {
    return t >= g_ps2RecompiledFunctionTableBase && t < g_ps2RecompiledFunctionTableEnd &&
           !(t & kInsnAlignMask);
}

/** Looks a function up in the table by its physical address. */
PS2Runtime::RecompiledFunction table_function(uint32_t t) {
    return g_ps2RecompiledFunctionTable[(t - g_ps2RecompiledFunctionTableBase) >> kInsnIndexShift];
}

/** Notes a guest call in the ring of recent calls and the optional call trace. */
void trace_call(uint32_t target) {
    g_lastpc = target;
    g_ring[g_ringi++ & kRingMask] = target;
    if (g_calltrace && g_calltrace_n) {
        dfs_write_text(g_calltrace, "%llu %08x\n", (unsigned long long)k_vblank_count(), target);
        if (--g_calltrace_n == 0 && std::fflush(g_calltrace) != 0) {
            std::perror("cannot write the call trace");
        }
    }
}

/** Tells whether the context stands at a resume label inside the function that just ran. */
bool at_resume_label(const R5900Context *ctx, uint32_t entry_ra,
                     PS2Runtime::RecompiledFunction fn) {
    return ctx->pc != entry_ra && in_function_table(ctx->pc) && table_function(ctx->pc) == fn;
}

/** Runs a recompiled function until it returns to its caller. A self recursive call is made by the
 *  generator as a goto inside the function, with $ra set to a label after the call. The function
 *  returns when the innermost frame does a jr $ra, with pc at that label. The function has a switch
 *  on pc at its start that resumes at the label. So it is called again while pc stays inside it. */
void run_recompiled(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime,
                    PS2Runtime::RecompiledFunction fn, uint32_t address) {
    const uint32_t entry_ra = (uint32_t)_mm_cvtsi128_si32(ctx->r[kRegRa]);
    fn(ram, ctx, runtime);
    // The table lists the resume labels of a function as entries that point at the function itself.
    while (at_resume_label(ctx, entry_ra, fn)) {
        static int nr = 0;
        if (nr++ < 1) {
            dfs_write_text(stderr,
                           "run: a self recursive call of function 0x%08x resumed at 0x%08x\n",
                           address, ctx->pc);
        }
        fn(ram, ctx, runtime);
    }
}
} // namespace

/** Runs the recompiled function at the program counter, past any native handler promoted there. */
void shim_run_recompiled_body(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    const uint32_t t = phys(ctx->pc);
    const auto fn = in_function_table(t) ? table_function(t) : nullptr;
    if (!fn) {
        char b[kShortMessageBytes];
        motech_text_message(b, sizeof b, "no function body at 0x%08x", t);
        missing(ctx, b);
    }
    const HostFrame frame(ctx, fn);
    run_recompiled(ram, ctx, runtime, fn, t);
}

/** Runs a guest call target, promoted natively or recompiled, and resumes self recursion. */
bool PS2Runtime::dispatchGuestBranch(uint8_t *ram, R5900Context *ctx, const GuestBranch &branch) {
    const GuestBranchKind kind = branch.kind;
    if (kind == GuestBranchKind::Return) {
        return true;
    }
    const uint32_t target = branch.target;
    uint32_t t = phys(target);
    if (!in_function_table(t)) {
        missing(ctx, "call target outside the program 0x" + std::to_string(t));
    }
    auto native = game_promote_lookup(t);
    auto fn = native ? native : table_function(t);
    if (!fn) {
        char b[kShortMessageBytes];
        motech_text_message(b, sizeof b, "no function at 0x%08x", t);
        missing(ctx, b);
    }
    if (native) {
        ++nativeCalls;
    }
    ++guestCalls;
    trace_call(target);
    const HostFrame frame(ctx, fn);
    if (native) {
        fn(ram, ctx, this);
    } else {
        run_recompiled(ram, ctx, this, fn, t);
    }
    return kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall;
}

/** Stops the run on a break instruction. */
void PS2Runtime::handleBreak(uint8_t *, R5900Context *c) {
    missing(c, "break instruction");
}

/** Stops the run on a processor exception. */
void PS2Runtime::SignalException(R5900Context *c, PS2Exception e) {
    missing(c, "exception " + std::to_string((int)e));
}

/** Stops the run on a jump out of the program and names the jump. */
void PS2Runtime::jumpOutsideProgram(R5900Context *c, uint32_t source, uint32_t instruction) {
    char b[kJumpMessageBytes];
    motech_text_message(b, sizeof b,
                        "jump outside the program to 0x%08x from 0x%08x (instruction 0x%08x, "
                        "ra 0x%08x, sp 0x%08x)",
                        c->pc, source, instruction, getRegU32(c, kRegRa), getRegU32(c, kRegSp));
    missing(c, b);
}

/** Stops the run on a VU0 microprogram, which the shim does not run. */
void PS2Runtime::executeVU0Microprogram(uint8_t *, R5900Context *c, uint32_t a) {
    char b[kShortMessageBytes];
    motech_text_message(b, sizeof b, "vu0 microprogram 0x%x", a);
    missing(c, b);
}

/** Reads the low word of a guest register. */
static uint32_t gpr(R5900Context *c, int r) {
    return (uint32_t)_mm_cvtsi128_si32(c->r[r]);
}

/** Sets the result register v0 to a sign extended word. */
static void setv0(R5900Context *c, uint32_t v) {
    c->r[2] = _mm_cvtsi64_si128((int64_t)(int32_t)v);
}

// Group one. The number is in v1. A negative number is the interrupt form of the call.

/** Takes a syscall of the guest and passes it to the kernel trap of the host. */
void PS2Runtime::handleSyscall(uint8_t *, R5900Context *c, uint32_t) {
    ++syscalls;
    g_rt = this;
    host.kernel_trap(static_cast<int>(gpr(c, kRegV1)), c);
}

namespace {
/** Answers a syscall that only needs a zero result. */
void trap_ok(R5900Context *c) {
    setv0(c, 0);
}

/** Sets the simulation to the rate of the video mode and tells the audio clock. */
void trap_set_gs_crt(R5900Context *c) {
    uint32_t omode = gpr(c, kRegA1);
    const MoTechTickRate rate = dfs::sys::tick_rate(omode == kOmodePal);
    k_set_tick_rate(rate);
    audio_set_tick_ns(dfs::sys::tick_ns(rate));
    setv0(c, 0);
}

/** Reads word i of the DECI2 argument block that a0 points at. */
uint32_t deci2_arg(uint32_t block, uint32_t i) {
    uint32_t v;
    std::memcpy(&v, g_ram + block + static_cast<size_t>(kWordBytes) * i, kWordBytes);
    return v;
}

/** Sends the text of a DECI2 call to stderr and returns its length. */
void deci2_send(R5900Context *c, uint32_t block) {
    uint32_t len = deci2_arg(block, 2);
    const char *t = (const char *)(g_ram + (deci2_arg(block, 1) & kGuestPhysMask));
    if (len > kDeci2HeaderBytes) {
        dfs_write_text(stderr, "tty: ");
        const size_t body = len - kDeci2HeaderBytes;
        if (std::fwrite(t + kDeci2HeaderBytes, 1, body, stderr) != body) {
            std::perror("cannot write the tty text");
        }
        if (t[len - 1] != '\n') {
            dfs_write_text(stderr, "\n");
        }
    }
    setv0(c, len);
}

/** Serves the tty of the program: its text goes to stderr. */
void trap_deci2(R5900Context *c) {
    auto &[handler, opt] = g_deci2;
    uint32_t fn = gpr(c, kRegA0), block = gpr(c, kRegA1) & kGuestPhysMask;
    if (fn == kDeci2Open) {
        opt = deci2_arg(block, 1);
        handler = deci2_arg(block, 2);
        setv0(c, 1);
    } else if (fn == kDeci2Poll && handler) {
        k_call_guest(handler, kDeci2Poll, 0, opt);
        k_call_guest(handler, kDeci2PollEvent, 0, opt);
        setv0(c, 0);
    } else if (fn == kDeci2Send) {
        deci2_send(c, block);
    } else if (fn == kDeci2Print) {
        dfs_write_text(stderr, "tty: %s\n",
                       (const char *)(g_ram + (deci2_arg(block, 0) & kGuestPhysMask)));
        setv0(c, 0);
    } else {
        setv0(c, 0);
    }
}

/** Answers the console setup: English, 4:3. Bit fields are version 2 and the language one. */
void trap_get_osd_config(R5900Context *c) {
    uint32_t v = (2u << kOsdVersionShift) | (1u << kOsdLanguageShift);
    std::memcpy(g_ram + (gpr(c, kRegA0) & kGuestPhysMask), &v, kWordBytes);
    setv0(c, 0);
}

/** Keeps the GS interrupt mask the guest sets. */
void trap_put_imr(R5900Context *c) {
    gs_imr = gpr(c, kRegA0);
    setv0(c, 0);
}

/** Answers that no SIF DMA transfer is pending. */
void trap_dma_stat(R5900Context *c) {
    setv0(c, (uint32_t)-1);
}

/** Returns the GS interrupt mask the guest set. */
void trap_get_imr(R5900Context *c) {
    setv0(c, (uint32_t)gs_imr);
}

/** Returns the end of the kernel heap. */
void trap_end_of_heap(R5900Context *c) {
    setv0(c, g_heap_end);
}

/** Serves RFU060, the kernel's SetupThread: a0 gp, a1 stack, a2 stack size. Returns sp. */
void trap_setup_thread(R5900Context *c) {
    uint32_t st = gpr(c, kRegA1);
    setv0(c, (st == kNoSize || st == 0) ? kMainStackTop : st + gpr(c, kRegA2) - kStackFrameBytes);
}

/** Serves RFU061, the kernel's heap setup: a0 heap start, a1 size or -1. Returns the heap end. */
void trap_setup_heap(R5900Context *c) {
    uint32_t sz = gpr(c, kRegA1);
    g_heap_end = (sz == kNoSize) ? kHeapEndUnbounded : gpr(c, kRegA0) + sz;
    setv0(c, g_heap_end);
}

/** Ends the run cleanly when the program calls Exit. */
void trap_exit(R5900Context *) {
    dfs_write_text(stderr, "boot: the program called Exit\n");
    shim_dump_trace(kTraceFile);
    shim_report(stderr);
    std::exit(0);
}

/** One syscall name and the function that serves it. */
struct TrapEntry {
    const char *name;
    void (*fn)(R5900Context *);
};

constexpr TrapEntry kTraps[] = {
    {"SetGsCrt", trap_set_gs_crt},
    {"FlushCache", trap_ok},
    {"iFlushCache", trap_ok},
    {"SetVSyncFlag", trap_ok},
    {"ResetEE", trap_ok},
    {"InitAlarm", trap_ok},
    {"CpuConfig", trap_ok},
    {"iCpuConfig", trap_ok},
    {"EnableCache", trap_ok},
    {"DisableCache", trap_ok},
    {"sceSifStopDma", trap_ok},
    {"SetOsdConfigParam", trap_ok},
    {"sceSifSetDChain", trap_ok},
    {"sceSifSetDma", trap_ok},
    {"ForceRead", trap_ok},
    {"ForceWrite", trap_ok},
    {"Deci2Call", trap_deci2},
    {"GetOsdConfigParam", trap_get_osd_config},
    {"GsPutIMR", trap_put_imr},
    {"iGsPutIMR", trap_put_imr},
    {"sceSifDmaStat", trap_dma_stat},
    {"GsGetIMR", trap_get_imr},
    {"iGsGetIMR", trap_get_imr},
    {"EndOfHeap", trap_end_of_heap},
    {"RFU060", trap_setup_thread},
    {"SetupThread", trap_setup_thread},
    {"RFU061", trap_setup_heap},
    {"Exit", trap_exit},
};

/** Serves a syscall by name from the trap table, telling whether the table held it. */
bool serve_trap(const std::string &name, R5900Context *c) {
    for (const TrapEntry &e : kTraps) {
        if (name == e.name) {
            e.fn(c);
            return true;
        }
    }
    return false;
}
} // namespace

/** Serves a syscall trap by the kernel of the shim first, then by the trap table. */
static void kernel_trap(int n, R5900Context *c) {
    auto it = g_sysnames.find(n);
    std::string name = it == g_sysnames.end() ? "?" : it->second;
    ++g_trapcount[name];
    if (k_syscall(name, c) || serve_trap(name, c)) {
        return;
    }
    char b[kMessageBytes];
    motech_text_message(b, sizeof b, "syscall %d %s", n, name.c_str());
    missing(c, b);
}

// Group two. The calls that set up answer at once. A call of an IOP server goes to the server of
// the shim.
namespace ps2_stubs {
/** Answers a write back of the data cache. */
void sceSifWriteBackDCache(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 0);
}

/** Answers the setup of the SIF RPC layer. */
void sceSifInitRpc(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 0);
}

/** Answers the setup of the IOP heap. */
void sceSifInitIopHeap(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 0);
}

/** Answers the setup of the SIF command layer. */
void sceSifInitCmd(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 0);
}

/** Answers the registration of a SIF command handler. */
void sceSifAddCmdHandler(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 0);
}

/** Answers a poll of an RPC status. */
void sceSifCheckStatRpc(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 0);
}

/** Copies each transfer of a SIF DMA table that targets the IOP into the sound memory. */
void sceSifSetDma(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    uint32_t tbl = gpr(c, kRegA0) & kGuestPhysMask, n = gpr(c, kRegA1);
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t src = 0, dst = 0, sz = 0;
        uint32_t entry = tbl + i * kSifDmatEntryBytes;
        if (entry + kSifDmatEndOffset > PS2_RAM_SIZE) {
            break;
        }
        std::memcpy(&src, ram + entry, kWordBytes);
        std::memcpy(&dst, ram + entry + kSifDmatDstOffset, kWordBytes);
        std::memcpy(&sz, ram + entry + kSifDmatSizeOffset, kWordBytes);
        uint32_t s = src & kGuestPhysMask;
        if (sz && s + sz <= PS2_RAM_SIZE) {
            sound_iop_write(dst, ram + s, sz);
        }
    }
    setv0(c, 1);
}

/** Answers that the IOP is in sync. */
void sceSifSyncIop(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 1);
}

/** Answers a reboot of the IOP as done. */
void sceSifRebootIop(uint8_t *, R5900Context *c, PS2Runtime *) {
    setv0(c, 1);
}

/** Binds an RPC client to a server slot numbered by the order the ids first appear. The client
 *  struct is a header of 16 bytes, then command, buf, cbuf, end_function, end_param, server. */
void sceSifBindRpc(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    uint32_t client = gpr(c, kRegA0) & kGuestPhysMask, id = gpr(c, kRegA1);
    size_t idx = 0;
    while (idx < g_rpc_ids.size() && g_rpc_ids[idx] != id) {
        ++idx;
    }
    if (idx == g_rpc_ids.size()) {
        g_rpc_ids.push_back(id);
    }
    uint32_t server = kRpcServerBase + (uint32_t)idx;
    std::memcpy(ram + client + kRpcServerOffset, &server, kWordBytes);
    dfs_write_text(stderr, "rpc: bind id 0x%08x\n", id);
    setv0(c, 0);
}

/** Hands out the next block of the IOP heap, rounded up to the heap alignment. */
void sceSifAllocIopHeap(uint8_t *, R5900Context *c, PS2Runtime *) {
    uint32_t at = g_iop_heap_top;
    g_iop_heap_top += (gpr(c, kRegA0) + kIopHeapAlign - 1) & ~(kIopHeapAlign - 1);
    setv0(c, at);
}
} // namespace ps2_stubs

namespace ps2_syscalls {
/** Stops the run on a SIF command, which no server of the shim takes. */
void sceSifSendCmd(uint8_t *, R5900Context *c, PS2Runtime *) {
    missing(c, "sif send cmd");
}

/** Answers a module load with a fresh id. The IOP module is not run. Its server is a part of
 *  the shim (RECOMP.md, group two). */
void sceSifLoadModule(uint8_t *ram, R5900Context *c, PS2Runtime *) {
    dfs_write_text(stderr, "iop: load module %s\n",
                   (const char *)(ram + (gpr(c, kRegA0) & kGuestPhysMask)));
    setv0(c, g_next_module++);
}

/** Calls an IOP server of the shim. The registers hold a0 client, a1 function, a2 mode, a3 send,
 *  t0 send size, t1 receive, t2 receive size, t3 end function, and stack 0 its argument. */
void sceSifCallRpc(uint8_t *ram, R5900Context *c, PS2Runtime *rt) {
    uint32_t client = gpr(c, kRegA0) & kGuestPhysMask, server;
    std::memcpy(&server, ram + client + kRpcServerOffset, kWordBytes);
    uint32_t slot = server - kRpcServerBase;
    uint32_t id = (server >= kRpcServerBase && slot < g_rpc_ids.size()) ? g_rpc_ids[slot] : 0;
    uint32_t endarg;
    std::memcpy(&endarg, ram + (gpr(c, kRegSp) & kGuestPhysMask), kWordBytes);
    setv0(c, 0);
    if (dfs::sys::diagnostics().rpc_log) {
        dfs_write_text(
            stderr,
            "rpc: call id 0x%08x fn %u mode %u send 0x%x/%u recv 0x%x/%u end 0x%x arg 0x%x\n", id,
            gpr(c, kRegA1), gpr(c, kRegA2), gpr(c, kRegA3), gpr(c, kRegT0), gpr(c, kRegT1),
            gpr(c, kRegT2), gpr(c, kRegT3), endarg);
    }
    const IopCall call{id,
                       gpr(c, kRegA1),
                       gpr(c, kRegA3),
                       gpr(c, kRegT0),
                       gpr(c, kRegT1),
                       gpr(c, kRegT2),
                       gpr(c, kRegT3),
                       endarg};
    if (!rt->host.sif_call(call)) {
        missing(c, "unserved SIF call");
    }
    setv0(c, 0);
}
} // namespace ps2_syscalls

void walk_ee(dfs::guest::StateIo &io) {
    using dfs::guest::fields;
    io.block(g_spr);
    fields(io, g_checkpoints, g_heap_end);
    dfs::guest::walk_map(io, g_regs, [](dfs::guest::StateIo &at, uint64_t &v) { at.value(v); });
    for (Timer &t : g_timers) {
        fields(io, t.start, t.mode, t.comp);
    }
    for (Chan &c : g_ch) {
        fields(io, c.chcr, c.madr, c.qwc, c.tadr, c.asr0, c.asr1, c.sadr);
    }
    fields(io, g_dctrl, g_dstat, g_dpcr, g_dsqwc, g_drbsr, g_drbor, g_dstadr, g_denablew,
           g_gif_ctrl, g_gif_mode);
    dfs::guest::walk_list(io, g_rpc_ids,
                          [](dfs::guest::StateIo &at, uint32_t &id) { at.value(id); });
    fields(io, g_deci2.handler, g_deci2.opt, g_iop_heap_top, g_next_module, g_gif_fifo.bytes,
           g_gif_fifo.have);
    fields(io, g_rt->stopRequested, g_rt->exitCode, g_rt->interpretedPC, g_rt->nativeCalls,
           g_rt->guestCalls, g_rt->syscalls);
}

/** Returns the host table the game library calls into. */
game_import_t shim_imports() {
    return {kernel_trap, iop_rpc, mmio_read, mmio_write, mmio_write128};
}

/** Builds the game library API when every import is present and the version promotes. */
std::optional<game_export_t> GetGameAPI(game_import_t imports) {
    const bool lacks_calls = !imports.kernel_trap || !imports.sif_call;
    const bool lacks_mmio = !imports.mmio_read || !imports.mmio_write || !imports.mmio_write128;
    if (lacks_calls || lacks_mmio) {
        return std::nullopt;
    }
    if (std::strcmp(game_version(), "unknown") != 0 &&
        !game_register_native_promotions(game_version())) {
        return std::nullopt;
    }
    return game_export_t(imports);
}

namespace {
/** Names the runtime and the memory of a boot for as long as it runs. */
struct BootBinding {
    /** Points the shim at the runtime of the boot and at its memory. */
    explicit BootBinding(PS2Runtime &runtime) {
        g_rt = &runtime;
        g_ram = runtime.rdram;
    }
    BootBinding(const BootBinding &) = delete;
    BootBinding &operator=(const BootBinding &) = delete;
    /** Drops the pointers of the finished boot. */
    ~BootBinding() {
        g_rt = nullptr;
        g_ram = nullptr;
    }
};

/** Starts the oracle when the diagnostics name it. False with a line on stderr when they name
 * half of it or it cannot start. */
bool start_oracle() {
    const auto &diag = dfs::sys::diagnostics();
    if (diag.oracle_functions.empty() && diag.oracle_record.empty()) {
        return true;
    }
    try {
        std::string functions;
        if (dfs::sys::read_file(diag.oracle_functions, functions) != dfs::sys::Read::ok) {
            throw std::runtime_error("cannot read diag_oracle_functions " + diag.oracle_functions);
        }
        std::FILE *record = std::fopen(diag.oracle_record.c_str(), "w");
        if (!record) {
            throw std::runtime_error("cannot write diag_oracle_record " + diag.oracle_record);
        }
        game_oracle_start(functions, record);
        return true;
    } catch (const std::exception &error) {
        dfs_write_text(stderr, "oracle: %s\n", error.what());
        return false;
    }
}
} // namespace

int game_export_t::boot(uint8_t *rdram, uint32_t entry) const {
    return boot(rdram, entry, [] { k_run_field(); });
}

/** Runs the program from its entry function until it returns and gives its exit code. */
int game_export_t::boot(uint8_t *rdram, uint32_t entry, const GuestDriver &drive) const {
    if (!rdram) {
        return 1;
    }
    R5900Context ctx;
    ctx.pc = entry;
    uint32_t t = phys(entry);
    if (!in_function_table(t)) {
        dfs_write_text(stderr,
                       "boot-missing: entry 0x%08x outside function table [0x%08x, 0x%08x)\n",
                       entry, g_ps2RecompiledFunctionTableBase, g_ps2RecompiledFunctionTableEnd);
        return 1;
    }
    // The oracle stands over every hook, so it goes on once the host has set them all.
    if (!start_oracle()) {
        return 1;
    }
    auto fn = game_promote_lookup(t);
    if (!fn) {
        fn = table_function(t);
    }
    if (!fn) {
        dfs_write_text(stderr, "boot-missing: no function at entry 0x%08x\n", entry);
        return 1;
    }
    PS2Runtime rt(host);
    rt.rdram = rdram;
    const BootBinding binding(rt);
    k_start(&ctx, fn);
    while (k_alive()) {
        drive();
    }
    game_oracle_stop();
    return rt.exitCode;
}
