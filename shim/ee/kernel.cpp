// SPDX-License-Identifier: GPL-3.0-or-later
// The shim's kernel (group one of RECOMP.md): cooperative threads with priorities, semaphores,
// alarms and the interrupt handlers. Every guest thread has its own host stack. Interrupts run at
// checkpoints, which the generated code reaches on each backward branch. The clock is the host
// clock plus the time skipped while every thread waited, so a headless run never sleeps unless
// the realtime diagnostics option is set. The traps of the thread and semaphore calls are in
// kernel_trap.cpp.
#include "ee/kernel_state.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_frame.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <time.h>
#if defined(_WIN32)
#include <mmsystem.h>
#endif
#include "client/snd_public.h"
#include "gs/gs_queue.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

using namespace kern;

std::map<int, Thread *> kern::g_threads;
std::map<int, Sema> kern::g_semas;
std::vector<Alarm> kern::g_alarms;
std::vector<Handler> kern::g_intc[kern::kHandlerSlots], kern::g_dmac[kern::kHandlerSlots];
std::map<int, int> kern::g_handler_cause;
Thread *kern::g_cur = nullptr;
Thread kern::g_main;
#if defined(_WIN32) || defined(__ANDROID__)
std::exception_ptr kern::worker_error;
#endif
int kern::g_next_thread = 2, kern::g_next_sema = 1, kern::g_next_alarm = 1,
    kern::g_next_handler = 1;
int64_t kern::g_seq = 0;
uint32_t kern::g_mask = 0, kern::g_dmac_en = 0;

namespace {

/** Mask of the low two bits that a guest code address must not have set. */
constexpr uint32_t kInstructionAlignMask = 3;
/** Shift that turns a byte offset in the function table into a word index. */
constexpr unsigned kWordShift = 2;
/** Bytes a guest callback frame takes below the stack pointer of the running thread. */
constexpr uint32_t kCallFrameBytes = 0x400;
/** Bytes an interrupt handler frame takes below the stack pointer of the running thread. */
constexpr uint32_t kInterruptFrameBytes = 0x600;
/** Stack top of the guest when no thread runs yet. */
constexpr uint32_t kDefaultStackTop = 0x01FFE000;
/** Mask of the interrupt controller mask register bits that the guest can toggle. */
constexpr uint32_t kIntcMaskBits = 0x7FFF;
/** INTC cause number of the start of vertical blank. */
constexpr int kCauseVblankOn = 2;
/** INTC cause number of the end of vertical blank. */
constexpr int kCauseVblankOff = 3;
/** INTC cause number of the graphics synthesizer. */
constexpr int kCauseGs = 0;
/** How long vertical blank lasts before its end interrupt, in nanoseconds. */
constexpr uint64_t kVblankOffDelayNs = 1400000;
/** How long an idle wait sleeps before it looks for a GS interrupt, in nanoseconds. */
constexpr uint64_t kIdleSliceNs = dfs::sys::kNsPerMillisecond;
/** How many checkpoints pass between looks for a GS interrupt, as a mask of the low bits. */
constexpr uint64_t kGsPollMask = 0xFF;
/** How many checkpoints pass between deliveries of pending interrupts, as a mask. */
constexpr uint64_t kDeliverMask = 0xFF;
/** How many idle rounds pass before the kernel reports a deadlock. */
constexpr int kDeadlockSpins = 3000;
/** Fields between two frame statistic reports. */
constexpr uint64_t kReportEveryFields = 600;
/** Most fields a late frame may owe the guest at once. */
constexpr uint32_t kMaxOwedFields = 2;

uint32_t g_stat = 0, g_pending_intc = 0, g_pending_dmac = 0;
uint32_t g_gp_default = 0;
uint64_t g_skip = 0, g_ck = 0;
uint64_t g_next_vblank = 0, g_next_vbloff = 0, g_vblanks = 0;
uint64_t g_host_menu_ns = 0;
bool g_in_irq = false, g_realtime = false, g_frame_stats = false;
uint64_t g_frame_stats_limit = 0;
dfs::sys::FrameProfile g_profile;
dfs::sys::FrameTelemetry g_telemetry(dfs::sys::kNtscFieldNs);
dfs::sys::VblankClock g_vclock(dfs::sys::kNtscFieldNs, kMaxOwedFields);
// The field period starts at the NTSC rate. SetGsCrt switches PAL to its own period.
uint64_t g_vblank_ns = dfs::sys::kNtscFieldNs;

/** Looks up the generated or promoted function that stands at a guest code address. */
game_native_fn guest_handler(uint32_t t) {
    if (!(t & kInstructionAlignMask) && t >= g_ps2RecompiledFunctionTableBase &&
        t < g_ps2RecompiledFunctionTableEnd) {
        if (auto fn = game_promote_lookup(t)) {
            return fn;
        }
        if (auto fn = g_ps2RecompiledFunctionTable[(t - g_ps2RecompiledFunctionTableBase) >>
                                                   kWordShift]) {
            return fn;
        }
    }
    shim_missing("Invalid guest callback " + std::to_string(t));
}

/** Prints the audio and frame statistics lines of the telemetry report. */
void report_frames() {
    g_profile.report(stderr, "vblank");
    g_telemetry.report(stderr);
    const AudioStats &audio = audio_stats();
    (void)std::fprintf(
        stderr, "telemetry: audio host_open=%d underruns=%llu queued=%llu played=%llu\n",
        audio.host_open, (unsigned long long)audio.host_underruns,
        (unsigned long long)audio.host_frames_queued, (unsigned long long)audio.host_frames_played);
}

/** Runs a guest function on a fresh context with its stack below the running thread. */
void call_handler(uint32_t fn, uint32_t gp, uint32_t a0, uint32_t a1, uint32_t a2) {
    R5900Context hc;
    R5900Context *cc = g_cur->ctx;
    setr(&hc, kRegSp, (gpr(cc, kRegSp) - kInterruptFrameBytes) & kStackAlignMask);
    setr(&hc, kRegGp, gp);
    setr(&hc, kRegA0, a0);
    setr(&hc, kRegA1, a1);
    setr(&hc, kRegA2, a2);
    setr(&hc, kRegRa, 0);
    hc.pc = fn;
    guest_handler(fn & kPhysicalMask)(g_ram, &hc, g_rt);
}

/** Runs one list of guest handlers for a cause, on a copy so a handler may edit the list. */
void run_handlers(std::vector<Handler> &v, int cause, uint32_t addr) {
    std::vector<Handler> copy = v;
    g_in_irq = true;
    for (auto &h : copy) {
        call_handler(h.fn, h.gp, (uint32_t)cause, h.arg, addr);
    }
    g_in_irq = false;
}

/** Lets the GS interrupts the raster thread raised since the last look reach the guest as INTC 0.
 */
void raise_gs_interrupts() {
    if (dfs::gs::take_interrupts()) {
        k_intc_raise(kCauseGs);
    }
}

/** Lets the host pause hook run, which on Android blocks while the app is in the background. */
void wait_if_paused() {
#ifdef __ANDROID__
    if (uint64_t paused = dfs::sys::android_wait_resumed())
        k_exclude_host_menu_time(paused);
#endif
}

/**
 * Sleeps until the deadline in slices, so a GS interrupt from the raster thread wakes the guest
 * within a millisecond instead of at the next field.
 */
void idle_with_gs_wake(uint64_t until) {
    for (uint64_t at = dfs::sys::monotonic_ns(); at < until; at = dfs::sys::monotonic_ns()) {
        dfs::sys::idle_until(std::min(until, at + kIdleSliceNs));
        if (dfs::gs::take_interrupts()) {
            k_intc_raise(kCauseGs);
            break;
        }
    }
}

/** Adds the time an idle wait took to the telemetry counters when it ends. */
struct IdleTime {
    dfs::sys::TelemetryCounters &counters;
    uint64_t start;
    /** Books the idle time of the scope into the counters when the counters are on. */
    ~IdleTime() {
        if (start) {
            counters.idle_ns += dfs::sys::monotonic_ns() - start;
        }
    }
};

/** Finds the time of the nearest event that the idle clock can skip to. */
uint64_t next_event_ns() {
    uint64_t next = g_next_vblank;
    if (g_next_vbloff && g_next_vbloff < next) {
        next = g_next_vbloff;
    }
    for (auto &a : g_alarms) {
        if (a.at < next) {
            next = a.at;
        }
    }
    return next;
}

/** Waits the real time until the next event, charging it to the idle counter. */
void idle_realtime(uint64_t span_ns) {
    auto &telemetry = dfs::sys::telemetry_counters();
    const uint64_t idle_start = telemetry.on ? dfs::sys::monotonic_ns() : 0;
    IdleTime idle{telemetry, idle_start};
    // The guest clock here is the host clock plus offsets that do not move during the wait.
    idle_with_gs_wake(dfs::sys::monotonic_ns() + span_ns);
}

/** Moves the clock to the next event, sleeping in real time mode and skipping otherwise. */
void skip_to_next_event() {
    const uint64_t next = next_event_ns();
    const uint64_t now = k_now_ns();
    if (next <= now) {
        return;
    }
    if (g_realtime) {
        idle_realtime(next - now);
    } else {
        g_skip += next - now;
    }
}

/** Prints every thread and semaphore, then stops the run because nothing can ever wake. */
[[noreturn]] void report_deadlock() {
    for (auto &kv : g_threads) {
        Thread *t = kv.second;
        (void)std::fprintf(stderr,
                           "thread %d entry 0x%08x prio %d state %d sema %d wakeups %d pc 0x%08x "
                           "ra 0x%08x sp 0x%08x\n",
                           t->id, t->entry, t->prio, t->state, t->wait_sema, t->wakeups,
                           t->ctx ? t->ctx->pc : 0, t->ctx ? gpr(t->ctx, kRegRa) : 0,
                           t->ctx ? gpr(t->ctx, kRegSp) : 0);
    }
    for (auto &kv : g_semas) {
        (void)std::fprintf(stderr, "sema %d count %d max %d waiters %zu\n", kv.first,
                           kv.second.count, kv.second.max, kv.second.waiters.size());
    }
    shim_missing("deadlock: every thread waits and no event comes");
}

/** Raises the end of vertical blank once its time has come. */
void raise_vblank_off(uint64_t now) {
    if (g_next_vbloff && now >= g_next_vbloff) {
        g_next_vbloff = 0;
        k_intc_raise(kCauseVblankOff);
    }
}

/** Runs every pending interrupt whose cause the guest has enabled. */
void drain_pending_intc() {
    while (g_pending_intc) {
        int cause = __builtin_ctz(g_pending_intc);
        g_pending_intc &= ~(1u << cause);
        if (g_mask & (1u << cause)) {
            run_handlers(g_intc[cause], cause, 0);
        }
    }
}

/** Runs every pending DMA handler whose channel the guest has enabled. True when any ran. */
bool drain_pending_dmac() {
    bool ran = false;
    while (g_pending_dmac) {
        int ch = __builtin_ctz(g_pending_dmac);
        g_pending_dmac &= ~(1u << ch);
        if (g_dmac_en & (1u << ch)) {
            run_handlers(g_dmac[ch], ch, 0);
            ran = true;
        }
    }
    return ran;
}

/** Books the host time of one field and ends the run when the frame limit is reached. */
void record_field_stats(uint64_t host_start, uint64_t audio_start) {
    auto &telemetry = dfs::sys::telemetry_counters();
    const uint64_t host_end = dfs::sys::monotonic_ns();
    telemetry.present_ns += audio_start - host_start;
    telemetry.audio_ns += host_end - audio_start;
    g_profile.frame(host_start, host_end - host_start);
    if (g_vblanks % kReportEveryFields == 0) {
        report_frames();
    }
    // A frame statistics limit above one ends the run after that many fields, for the frame
    // timing test.
    if (g_frame_stats_limit > 1 && g_vblanks == g_frame_stats_limit) {
        report_frames();
        gs_stats(stderr);
        (void)std::fflush(stderr);
        std::_Exit(0);
    }
}

/** Shows one owed field: converts it when last, then raises its interrupt. */
void deliver_field(uint32_t index, uint32_t owed) {
    auto &telemetry = dfs::sys::telemetry_counters();
    ++g_vblanks;
    const uint64_t host_start = dfs::sys::monotonic_ns();
    gs_vblank(index + 1 == owed);
    if (k_vblank_hook) {
        k_vblank_hook();
    }
    const uint64_t audio_start = telemetry.on ? dfs::sys::monotonic_ns() : 0;
    audio_vblank();
    if (g_frame_stats) {
        record_field_stats(host_start, audio_start);
    }
    k_intc_raise(kCauseVblankOn);
    g_next_vbloff = k_now_ns() + kVblankOffDelayNs;
    // Each owed field reaches the guest as its own interrupt.
    if (index + 1 < owed) {
        drain_pending_intc();
    }
}

/**
 * Delivers the fields of the real time clock. The guest clock is a fixed rate wall clock. A frame
 * that was slow to draw or show owes the fields it missed, up to a small bound, so the game keeps
 * its speed whatever the display costs. Only the last owed field is converted and shown.
 */
void deliver_realtime_fields(uint64_t now) {
    if (g_vclock.next() == 0) {
        g_vclock.due(now);
    }
    const uint32_t owed = g_vclock.due(now);
    g_next_vblank = g_vclock.next();
    auto &telemetry = dfs::sys::telemetry_counters();
    if (owed && telemetry.on) {
        telemetry.gs_ns += dfs::gs::take_busy_ns();
        g_telemetry.field(telemetry.take(dfs::sys::monotonic_ns(), owed));
    }
    for (uint32_t i = 0; i < owed; ++i) {
        deliver_field(i, owed);
    }
}

/** Delivers the fields of the work clock, one per field period that the guest has used. */
void deliver_stepped_fields(uint64_t now) {
    while (now >= g_next_vblank) {
        g_next_vblank += g_vblank_ns;
        ++g_vblanks;
        g_next_vbloff = now + kVblankOffDelayNs;
        gs_vblank();
        if (k_vblank_hook) {
            k_vblank_hook();
        }
        audio_vblank();
        k_intc_raise(kCauseVblankOn);
    }
}

/** Calls the handler of each alarm whose time has come and drops the alarm. */
void run_due_alarms(uint64_t now) {
    for (size_t i = 0; i < g_alarms.size();) {
        if (now < g_alarms[i].at) {
            ++i;
            continue;
        }
        Alarm a = g_alarms[i];
        g_alarms.erase(g_alarms.begin() + (std::ptrdiff_t)i);
        g_in_irq = true;
        call_handler(a.handler, gpr(g_cur->ctx, kRegGp), (uint32_t)a.id, a.ticks, a.arg);
        g_in_irq = false;
    }
}

/** Runs the interrupts, DMA handlers, alarms and field events that are due. */
void deliver() {
    if (g_in_irq) {
        return;
    }
    wait_if_paused();
    raise_gs_interrupts();
    // Let a completed DMA wake its waiter and cancel any timeout alarm first.
    if (g_pending_dmac && drain_pending_dmac()) {
        return;
    }
    uint64_t now = k_now_ns();
    if (g_next_vblank == 0) {
        g_next_vblank = now + g_vblank_ns;
    }
    raise_vblank_off(now);
    if (g_realtime) {
        deliver_realtime_fields(now);
    } else {
        deliver_stepped_fields(now);
    }
    raise_vblank_off(now);
    run_due_alarms(now);
    drain_pending_intc();
    drain_pending_dmac();
}

} // namespace

/** Frees the host context of a thread and its guest register block. */
kern::Thread::~Thread() {
    if (id == 1) {
        return; // The entry thread borrows its context.
    }
#if defined(_WIN32)
    if (fiber)
        DeleteFiber(fiber);
#elif defined(__ANDROID__)
    retire();
#else
    if (host_stack && host_stack != MAP_FAILED) {
        munmap(host_stack, kHostStackBytes);
    }
#endif
    delete ctx;
}

void (*k_vblank_hook)() = nullptr;

/** Removes host menu time from the guest clock so a paused menu does not advance it. */
void k_exclude_host_menu_time(uint64_t ns) {
    g_host_menu_ns += ns;
    if (dfs::sys::telemetry_counters().on) {
        dfs::sys::telemetry_counters().excluded_ns += ns;
    }
}

/** Switches the field period of the clock, for example from NTSC to PAL. */
void k_set_vblank_ns(uint64_t ns) {
    if (ns) {
        g_vblank_ns = ns;
        g_vclock.set_period(ns);
        g_telemetry.set_period(ns);
    }
}

/**
 * Reads the clock of the program. In real time mode it is the host clock. Otherwise the clock is
 * the work done: each backward branch, each call and each pair of the VU1 costs a fixed time, so a
 * slow host does not make the program's own timeouts fire, and the run is the same each time.
 */
uint64_t k_now_ns() {
    if (g_realtime) {
        return dfs::sys::monotonic_ns() + g_skip - g_host_menu_ns;
    }
    return shim_work_ns() + g_skip;
}

/** Reads the interrupt status register of the controller. */
uint32_t k_intc_stat() {
    return g_stat;
}

/** Clears the status bits that the guest wrote as ones. */
void k_intc_stat_write(uint32_t v) {
    g_stat &= ~v;
}

/** Reads the interrupt mask register of the controller. */
uint32_t k_intc_mask() {
    return g_mask;
}

/** Toggles the mask bits that the guest wrote as ones. */
void k_intc_mask_write(uint32_t v) {
    g_mask ^= (v & kIntcMaskBits);
}

/** Counts the fields delivered to the guest so far. */
uint64_t k_vblank_count() {
    return g_vblanks;
}

/** Marks an interrupt cause as pending so its handlers run at the next checkpoint. */
void k_intc_raise(int cause) {
    g_stat |= 1u << cause;
    g_pending_intc |= 1u << cause;
}

/** Marks a DMA channel as pending so its handlers run at the next checkpoint. */
void k_dmac_raise(int ch) {
    g_pending_dmac |= 1u << ch;
}

/** Reads the low word of a general register of a guest context. */
uint32_t kern::gpr(R5900Context *c, int r) {
    return (uint32_t)_mm_cvtsi128_si32(c->r[r]);
}

/** Writes a sign extended word into a general register of a guest context. */
void kern::setr(R5900Context *c, int r, uint32_t v) {
    c->r[r] = _mm_cvtsi64_si128((int64_t)(int32_t)v);
}

/** Calls a guest function from the host with up to four arguments and waits for it. */
void k_call_guest(uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    R5900Context hc;
    R5900Context *cc = g_cur ? g_cur->ctx : nullptr;
    uint32_t sp = cc ? gpr(cc, kRegSp) - kCallFrameBytes : kDefaultStackTop;
    setr(&hc, kRegSp, sp & kStackAlignMask);
    setr(&hc, kRegGp, cc ? gpr(cc, kRegGp) : g_gp_default);
    setr(&hc, kRegA0, a0);
    setr(&hc, kRegA1, a1);
    setr(&hc, kRegA2, a2);
    setr(&hc, kRegA3, a3);
    setr(&hc, kRegRa, 0);
    hc.pc = addr;
    guest_handler(addr & kPhysicalMask)(g_ram, &hc, g_rt);
}

/** Picks the ready thread of the best priority, counting the running one when asked. */
Thread *kern::best_ready(bool include_cur) {
    Thread *b = nullptr;
    for (auto &kv : g_threads) {
        Thread *t = kv.second;
        if (t->state != T_READY && !(include_cur && t == g_cur && t->state == T_RUN)) {
            continue;
        }
        if (!b || t->prio < b->prio || (t->prio == b->prio && t->seq < b->seq)) {
            b = t;
        }
    }
    return b;
}

/** Gives the cpu to a thread and returns when the caller is scheduled again. */
void kern::switch_to(Thread *t) {
    if (t == g_cur) {
        t->state = T_RUN;
        return;
    }
    Thread *old = g_cur;
    if (old->state == T_RUN) {
        old->state = T_READY;
        old->seq = ++g_seq;
    }
    t->state = T_RUN;
    g_cur = t;
#if defined(_WIN32)
    SwitchToFiber(t->fiber);
#elif defined(__ANDROID__)
    t->resume.release();
    old->wait();
#else
    swapcontext(&old->uc, &t->uc);
#endif
    g_cur = old;
    old->state = T_RUN;
#if defined(_WIN32) || defined(__ANDROID__)
    if (old == &g_main && worker_error)
        std::rethrow_exception(worker_error);
#endif
}

/** Keeps the cpu with the current thread unless a thread of a better priority is ready. */
void kern::preempt() {
    if (g_in_irq) {
        return;
    }
    Thread *b = best_ready(true);
    if (b && b != g_cur && b->prio < g_cur->prio) {
        static int64_t front = 0;
        g_cur->state = T_READY;
        g_cur->seq = --front;
        switch_to(b);
    }
}

/** Runs another thread after the current one blocked, idling the clock when none is ready. */
void kern::block_cur() {
    for (int spin = 0;; ++spin) {
        wait_if_paused();
        deliver();
        Thread *b = best_ready(false);
        if (b) {
            switch_to(b);
            return;
        }
        skip_to_next_event();
        if (spin > kDeadlockSpins) {
            report_deadlock();
        }
    }
}

/** Marks a thread ready and queues it behind the others of its priority. */
void kern::wake(Thread *t) {
    t->state = T_READY;
    t->seq = ++g_seq;
}

/** Runs a guest thread entry on its host stack. The pointer arrives in two halves. */
void kern::thread_main(unsigned lo, unsigned hi) {
    Thread *t = static_cast<Thread *>(pointer_from_halves(lo, hi));
    uint32_t a = t->entry & kPhysicalMask;
    t->ctx->pc = t->entry;
    auto fn = guest_handler(a);
    fn(g_ram, t->ctx, g_rt);
    // the thread returned: it exits
    t->state = T_DORMANT;
    block_cur();
    shim_missing("a dormant thread was resumed");
}

/** Runs due interrupts and gives way to a better thread at a backward branch. */
void k_checkpoint() {
    wait_if_paused();
    if ((g_ck & kGsPollMask) == kGsPollMask) {
        raise_gs_interrupts();
    }
    if ((++g_ck & kDeliverMask) == 0 || g_pending_intc || g_pending_dmac) {
        deliver();
        preempt();
    }
}

/** Stops the raster thread and frees every guest thread. */
void k_shutdown() {
    if (dfs::gs::running()) {
        dfs::gs::stop();
    }
    for (auto [id, thread] : g_threads) {
        if (thread != &g_main) {
            delete thread;
        }
    }
    g_threads.clear();
#ifdef _WIN32
    timeEndPeriod(1);
    ConvertFiberToThread();
#endif
}

/** Resets the clock and the scheduler and makes the entry thread the running one. */
void k_init() {
#if defined(_WIN32) || defined(__ANDROID__)
    worker_error = nullptr;
#endif
    g_host_menu_ns = 0;
    const auto &diag = dfs::sys::diagnostics();
    g_frame_stats = diag.telemetry_fields > 0;
    g_frame_stats_limit = diag.telemetry_fields;
    dfs::sys::telemetry_counters() = {};
    dfs::sys::telemetry_counters().on = g_frame_stats;
    g_telemetry = dfs::sys::FrameTelemetry(g_vblank_ns);
    g_vclock.restart();
    g_realtime = diag.realtime;
#ifdef _WIN32
    timeBeginPeriod(1);
    g_main.fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    if (!g_main.fiber)
        shim_missing("Cannot initialize guest scheduler");
#endif
    g_main.id = 1;
    g_main.prio = 1;
    g_main.state = T_RUN;
    g_main.ctx = nullptr; // the boot code gives the context at the first trap
    g_threads[1] = &g_main;
    g_cur = &g_main;
}
