// SPDX-License-Identifier: GPL-3.0-or-later
// The shim's kernel (group one of RECOMP.md): cooperative threads with priorities, semaphores,
// alarms and the interrupt handlers. Every guest thread has its own host stack. Interrupts run at
// checkpoints, which the generated code reaches on each backward branch. The clock is the host
// clock plus the time skipped while every thread waited, so a headless run never sleeps unless
// the realtime diagnostics option is set. The traps of the thread and semaphore calls are in
// kernel_trap.cpp.
#include "ee/guest_parts.h"
#include "ee/kernel_state.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_frame.h"
#include "sys/sys_public.h"
#include "sys/sys_telemetry.h"
#include "sys/sys_threads.h"
#include "sys/sys_time.h"
#include <time.h>
#if defined(_WIN32)
#include <mmsystem.h>
#endif
#include "client/snd_public.h"
#include "gs/gs_queue.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>
extern "C" {
#include <motech/profiler.h>
#if MOTECH_PROFILE
#include <motech_profiler.h>
#endif
}

using namespace kern;

std::map<int, Thread *> kern::g_threads;
std::map<int, Sema> kern::g_semas;
std::vector<Alarm> kern::g_alarms;
std::vector<Handler> kern::g_intc[kern::kHandlerSlots], kern::g_dmac[kern::kHandlerSlots];
std::map<int, int> kern::g_handler_cause;
Thread *kern::g_cur = nullptr;
Thread kern::g_main;
Thread kern::g_host;
std::exception_ptr kern::worker_error;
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
/** How many deliveries a due field waits for a moment with no host frame in the way. */
constexpr uint32_t kFlatTries = 4096;
/** Low word of a thread pointer, as it is passed to the thread entry. */
[[maybe_unused]] constexpr uintptr_t kLowWordMask = 0xFFFFFFFFu;

uint32_t g_stat = 0, g_pending_intc = 0, g_pending_dmac = 0;
uint32_t g_gp_default = 0;
uint64_t g_skip = 0, g_ck = 0;
uint64_t g_next_vblank = 0, g_next_vbloff = 0, g_vblanks = 0;
uint64_t g_host_menu_ns = 0;
bool g_in_irq = false, g_realtime = false, g_frame_stats = false;
// The host side steps the guest one field at a time. A field starts once the host granted it.
bool g_hosted = false, g_granted = false, g_ended = false, g_silent = false;
uint32_t g_flat_tries = 0;
int64_t g_front_seq = 0;
GuestCore g_core;
game_native_fn g_entry = nullptr;
uint64_t g_frame_stats_limit = 0;
dfs::sys::FrameProfile g_profile;
dfs::sys::FrameTelemetry g_telemetry(dfs::sys::kNtscFieldNs);
// The simulation runs at the NTSC rate until SetGsCrt asks for the PAL one. The clock decides when
// a field starts, and the vertical blank interrupt follows from it.
MoTechTickRate g_tick_rate = dfs::sys::kNtscRate;
dfs::sys::SimClock g_sim_clock(dfs::sys::kNtscRate, kMaxOwedFields);

bool await_grant();
[[noreturn]] void leave_guest();
void run_from_entry(Thread *t);
void run_from_state(Thread *t);
void end_entry_thread();
using dfs::guest::fields;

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
    dfs_write_text(stderr, "telemetry: audio host_open=%d underruns=%llu queued=%llu played=%llu\n",
                   audio.host_open, (unsigned long long)audio.host_underruns,
                   (unsigned long long)audio.host_frames_queued,
                   (unsigned long long)audio.host_frames_played);
    dfs::sys::write_thread_times(stderr, g_vblanks);
}

/** Holds interrupts and thread changes back while it lives. The host runs a guest function on the
 *  stack of the running thread, so nothing else may use that stack before the function returns.
 * What comes due meanwhile stays pending until the next checkpoint. */
class InterruptHold {
  public:
    InterruptHold() : before_(std::exchange(g_in_irq, true)) {}
    ~InterruptHold() {
        g_in_irq = before_;
    }
    InterruptHold(const InterruptHold &) = delete;
    InterruptHold &operator=(const InterruptHold &) = delete;

  private:
    bool before_;
};

/** Runs a guest function on a fresh context with its stack below the code that runs now. */
void call_handler(uint32_t fn, uint32_t gp, uint32_t a0, uint32_t a1, uint32_t a2) {
    R5900Context hc;
    R5900Context *cc = g_cur->live();
    setr(&hc, kRegSp, (gpr(cc, kRegSp) - kInterruptFrameBytes) & kStackAlignMask);
    setr(&hc, kRegGp, gp);
    setr(&hc, kRegA0, a0);
    setr(&hc, kRegA1, a1);
    setr(&hc, kRegA2, a2);
    setr(&hc, kRegRa, 0);
    hc.pc = fn;
    const auto handler = guest_handler(fn & kPhysicalMask);
    const HostFrame frame(&hc, handler);
    handler(g_ram, &hc, g_rt);
}

/** Runs one list of guest handlers for a cause, on a copy so a handler may edit the list. */
void run_handlers(std::vector<Handler> &v, int cause, uint32_t addr) {
    std::vector<Handler> copy = v;
    const InterruptHold hold;
    for (auto &h : copy) {
        call_handler(h.fn, h.gp, (uint32_t)cause, h.arg, addr);
    }
}

/** Lets the GS interrupts the raster thread raised since the last look reach the guest as INTC 0.
 */
void raise_gs_interrupts() {
    if (g_realtime && dfs::gs::take_interrupts()) {
        k_intc_raise(kCauseGs);
    }
}

/** Lets the GS interrupts of a stepped run reach the guest. It waits for the raster thread, so the
 *  moment depends on the work of the guest and never on the speed of a thread. */
void settle_gs_interrupts() {
    if (!g_realtime && dfs::gs::running()) {
        dfs::gs::drain();
        if (dfs::gs::take_interrupts()) {
            k_intc_raise(kCauseGs);
        }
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
    MOTECH_PROFILE_BEGIN(idle_zone, "Field Wait", MOTECH_PROFILE_TAG_ENGINE, MOTECH_PROFILE_WAIT);
    idle_with_gs_wake(dfs::sys::monotonic_ns() + span_ns);
    MOTECH_PROFILE_END(idle_zone);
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
        return;
    }
    settle_gs_interrupts();
    if (g_pending_intc == 0) {
        g_skip += next - now;
    }
}

/** Prints every thread and semaphore, then stops the run because nothing can ever wake. */
[[noreturn]] void report_deadlock() {
    for (auto &kv : g_threads) {
        Thread *t = kv.second;
        R5900Context *const c = t->live();
        const auto pc = c ? c->pc : 0;
        const auto ra = c ? gpr(c, kRegRa) : 0;
        const auto sp = c ? gpr(c, kRegSp) : 0;
        dfs_write_text(stderr,
                       "thread %d entry 0x%08x prio %d state %d sema %d wakeups %d pc 0x%08x "
                       "ra 0x%08x sp 0x%08x\n",
                       t->id, t->entry, t->prio, t->state, t->wait_sema, t->wakeups, pc, ra, sp);
    }
    for (auto &kv : g_semas) {
        dfs_write_text(stderr, "sema %d count %d max %d waiters %zu\n", kv.first, kv.second.count,
                       kv.second.max, kv.second.waiters.size());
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

/** Ends a run that reached its field limit or wrote its last capture. Reports, closes the sinks and
 *  exits at once, so no further field runs. */
[[noreturn]] void end_run() {
    report_frames();
    gs_stats(stderr);
    audio_shutdown();
    bool closed = true;
#if MOTECH_PROFILE
    // The exit below runs no exit handler, so a profile run of the switch ends here.
    const int profiled = motech_profiler_stop();
    closed = profiled == MOTECH_OK || profiled == MOTECH_ERR_NOT_FOUND;
#endif
    const bool flushed = std::fflush(nullptr) == 0;
    std::_Exit(closed && flushed ? 0 : 1);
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
        end_run();
    }
}

/** Starts what a tick of the simulation shows, reads and plays: the picture, the pads and the
 * sound. Returns when the sound began, for the telemetry. */
uint64_t start_tick(bool shown) {
    ++g_vblanks;
    MOTECH_PROFILE_BEGIN(show_zone, "Field Show", MOTECH_PROFILE_TAG_RENDER, MOTECH_PROFILE_CPU);
    const bool captured_last = gs_tick(shown && !g_silent);
    MOTECH_PROFILE_END(show_zone);
    if (captured_last) {
        end_run();
    }
    if (k_tick_hook) {
        k_tick_hook();
    }
    const uint64_t audio_start = dfs::sys::telemetry_counters().on ? dfs::sys::monotonic_ns() : 0;
    MOTECH_PROFILE_BEGIN(sound_zone, "Field Sound", MOTECH_PROFILE_TAG_AUDIO, MOTECH_PROFILE_CPU);
    audio_tick(!g_silent);
    MOTECH_PROFILE_END(sound_zone);
    // One field of the guest is one frame of the profile and of a frame budget.
    MOTECH_PROFILE_FRAME_END();
    return audio_start;
}

/** Raises the vertical blank of the guest and sets its end. It is an event that a tick causes and
 * it starts nothing on the host. */
void raise_vblank(uint64_t now) {
    k_intc_raise(kCauseVblankOn);
    g_next_vbloff = now + kVblankOffDelayNs;
}

/** Runs one owed tick of the real time clock. Only the last one shows a picture. */
void run_owed_tick(uint32_t index, uint32_t owed) {
    const uint64_t host_start = dfs::sys::monotonic_ns();
    const uint64_t audio_start = start_tick(index + 1 == owed);
    if (g_frame_stats) {
        record_field_stats(host_start, audio_start);
    }
    raise_vblank(k_now_ns());
    // Each owed tick reaches the guest as its own interrupt.
    if (index + 1 < owed) {
        drain_pending_intc();
    }
}

/** Gives the cpu from one host context to another. */
void pass_cpu([[maybe_unused]] Thread *from, Thread *to) {
#if defined(_WIN32)
    SwitchToFiber(to->fiber);
#elif defined(__ANDROID__)
    to->resume.release();
    from->wait();
#else
    // The host side runs on the own stack of its thread. The profiler keeps one list per stack.
    MOTECH_PROFILE_STACK(to == &g_host ? nullptr : to);
    if (from == &g_host) {
        from->watch.adopt();
    }
    to->watch.enter();
    swapcontext(&from->uc, &to->uc);
#endif
}

/** Waits until the host side asks for the next field. False when a stepped field should wait for
 *  a moment without host frames, which a saved state needs. Such a moment can come only in a
 * program with an interpreter and while a thread can run. When every thread waits, only the field
 * wakes one, so it starts at once. A field that waited long enough starts anyway, and a save then
 * says that the state is not flat. */
bool await_grant() {
    if (!g_hosted) {
        return true;
    }
    if (!g_granted) {
        const bool can_flatten = !g_realtime && g_core.resume && best_ready(true);
        if (can_flatten && !k_flat() && ++g_flat_tries < kFlatTries) {
            return false;
        }
        pass_cpu(g_cur, &g_host);
    }
    g_flat_tries = 0;
    g_granted = false;
    return true;
}

/**
 * Runs the ticks that the simulation clock owes. It is a fixed rate wall clock. A frame
 * that was slow to draw or show owes the fields it missed, up to a small bound, so the game keeps
 * its speed whatever the display costs. Only the last owed field is converted and shown.
 */
void run_realtime_ticks(uint64_t now) {
    const uint32_t owed = g_sim_clock.advance(now);
    g_next_vblank = g_sim_clock.next_ns();
    auto &telemetry = dfs::sys::telemetry_counters();
    if (owed && telemetry.on) {
        telemetry.gs_ns += dfs::gs::take_busy_ns();
        g_telemetry.field(telemetry.take(dfs::sys::monotonic_ns(), owed));
    }
    for (uint32_t i = 0; i < owed; ++i) {
        if (i > 0) {
            (void)await_grant();
        }
        run_owed_tick(i, owed);
    }
}

/** Runs one tick of the work clock. */
void run_stepped_tick(uint64_t now) {
    g_next_vblank += dfs::sys::tick_ns(g_tick_rate);
    (void)start_tick(true);
    raise_vblank(now);
}

/** Tells whether a field of either clock is due. */
bool field_due(uint64_t now) {
    if (g_realtime && g_sim_clock.next_ns() == 0) {
        (void)g_sim_clock.advance(now); // anchors
    }
    return now >= (g_realtime ? g_sim_clock.next_ns() : g_next_vblank);
}

/** Delivers every field that is due, each one once the host side granted it. */
void deliver_due_fields() {
    for (uint64_t now = k_now_ns(); field_due(now); now = k_now_ns()) {
        settle_gs_interrupts();
        if (!await_grant()) {
            return;
        }
        if (g_realtime) {
            run_realtime_ticks(k_now_ns());
        } else {
            run_stepped_tick(now);
        }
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
        const InterruptHold hold;
        call_handler(a.handler, gpr(g_cur->live(), kRegGp), (uint32_t)a.id, a.ticks, a.arg);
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
        g_next_vblank = now + dfs::sys::tick_ns(g_tick_rate);
    }
    raise_vblank_off(now);
    deliver_due_fields();
    now = k_now_ns();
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

void (*k_tick_hook)() = nullptr;

/** Removes host menu time from the guest clock so a paused menu does not advance it. */
void k_exclude_host_menu_time(uint64_t ns) {
    g_host_menu_ns += ns;
    if (dfs::sys::telemetry_counters().on) {
        dfs::sys::telemetry_counters().excluded_ns += ns;
    }
}

void k_set_tick_rate(MoTechTickRate rate) {
    g_tick_rate = rate;
    g_sim_clock.set_rate(rate);
    g_telemetry.set_period(dfs::sys::tick_ns(rate));
}

MoTechTickRate k_tick_rate() {
    return g_tick_rate;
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

/** Calls a guest function from the host with up to four arguments and waits for it. No field starts
 *  and no other thread runs before it returns. */
void k_call_guest(uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    R5900Context hc;
    R5900Context *cc = g_cur ? g_cur->live() : nullptr;
    uint32_t sp = cc ? gpr(cc, kRegSp) - kCallFrameBytes : kDefaultStackTop;
    setr(&hc, kRegSp, sp & kStackAlignMask);
    setr(&hc, kRegGp, cc ? gpr(cc, kRegGp) : g_gp_default);
    setr(&hc, kRegA0, a0);
    setr(&hc, kRegA1, a1);
    setr(&hc, kRegA2, a2);
    setr(&hc, kRegA3, a3);
    setr(&hc, kRegRa, 0);
    hc.pc = addr;
    const HostFrame frame(&hc, nullptr);
    const InterruptHold hold;
    guest_handler(addr & kPhysicalMask)(g_ram, &hc, g_rt);
}

/** Picks the ready thread of the best priority, counting the running one when asked. */
Thread *kern::best_ready(bool include_cur) {
    Thread *b = nullptr;
    for (auto &kv : g_threads) {
        Thread *t = kv.second;
        const bool running = include_cur && t == g_cur && t->state == T_RUN;
        if (t->state != T_READY && !running) {
            continue;
        }
        const bool older = b && t->prio == b->prio && t->seq < b->seq;
        if (!b || t->prio < b->prio || older) {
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
    pass_cpu(old, t);
    g_cur = old;
    old->state = T_RUN;
}

/** Keeps the cpu with the current thread unless a thread of a better priority is ready. */
void kern::preempt() {
    if (g_in_irq) {
        return;
    }
    Thread *b = best_ready(true);
    if (b && b != g_cur && b->prio < g_cur->prio) {
        g_cur->state = T_READY;
        g_cur->seq = --g_front_seq;
        switch_to(b);
    }
}

/** Runs another thread after the current one blocked, idling the clock when none is ready. */
void kern::block_cur() {
    if (g_in_irq) {
        shim_missing("a guest function that the host called waits");
    }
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

namespace {
/** Ends the guest and hands the cpu to the host side, which never gives it back. */
[[noreturn]] void leave_guest() {
    g_ended = true;
    pass_cpu(g_cur, &g_host);
    shim_missing("an ended guest was resumed");
}

/** Runs a thread from its entry function. */
void run_from_entry(Thread *t) {
    const auto fn = t == &g_main ? g_entry : guest_handler(t->entry & kPhysicalMask);
    if (t != &g_main) {
        t->ctx->pc = t->entry;
    }
    const HostFrame frame(t->ctx, fn);
    fn(g_ram, t->ctx, g_rt);
}

/** Goes on with a loaded thread. The one that stood at the field boundary first ends the delivery
 *  it had begun, as the saved run did. */
void run_from_state(Thread *t) {
    const bool at_boundary = t->resume_from == Resume::AtBoundary;
    t->resume_from = Resume::InPlace;
    if (at_boundary && t->state != T_RUN) {
        block_cur();
    } else if (at_boundary) {
        deliver();
        preempt();
    }
    g_core.resume(g_ram, t->ctx, g_rt);
}
} // namespace

/** Names the registers of the running thread and counts the frame, unless the interpreter itself is
 *  called. */
HostFrame::HostFrame(R5900Context *registers, game_native_fn fn)
    : thread_(g_cur), before_(thread_ ? std::exchange(thread_->inner, registers) : nullptr),
      counted_(thread_ && fn != g_core.run) {
    if (counted_) {
        ++thread_->nested;
    }
}

/** Gives the thread its registers from before and takes the frame off its count. */
HostFrame::~HostFrame() {
    if (thread_) {
        thread_->inner = before_;
    }
    if (counted_) {
        --thread_->nested;
    }
}

/** Runs a guest thread entry on its host stack. The pointer arrives in two halves. */
void kern::thread_main(unsigned lo, unsigned hi) {
    Thread *t = static_cast<Thread *>(pointer_from_halves(lo, hi));
    if (t->resume_from == Resume::InPlace) {
        run_from_entry(t);
    } else {
        run_from_state(t);
    }
    if (t == &g_main) {
        leave_guest();
    }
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

/** Frees the host context that a finished run of the thread left behind. */
void kern::release_host_context([[maybe_unused]] Thread *t) {
#if defined(_WIN32)
    if (t->fiber) {
        DeleteFiber(t->fiber);
        t->fiber = nullptr;
    }
#elif defined(__ANDROID__)
    t->retire();
#endif
}

namespace {
/** Runs a guest thread and keeps the exception that ends it for the host side. */
[[maybe_unused]] void guarded_thread_main(unsigned lo, unsigned hi) {
#if defined(__ANDROID__)
    try {
        thread_main(lo, hi);
    } catch (Thread::Stopped &) {
        throw;
    } catch (...) {
        worker_error = std::current_exception();
    }
#else
    try {
        thread_main(lo, hi);
    } catch (...) {
        worker_error = std::current_exception();
    }
#endif
    leave_guest();
}

#if defined(_WIN32)
/** The entry of a thread fiber. Windows names the calling convention of a fiber start routine,
 *  which differs from the C++ default on 32-bit x86, so a lambda cannot stand in for it. */
void WINAPI fiber_entry(void *data) {
    const uint64_t p = pointer_token(data);
    guarded_thread_main(unsigned(p), unsigned(p >> kHalfPointerBits));
}
#endif

/** The bytes of host stack a thread runs on. */
[[maybe_unused]] size_t host_stack_bytes(const Thread *t) {
    return t == &g_main ? kEntryStackBytes : kHostStackBytes;
}

/** Frees the host side of the entry thread. */
void end_entry_thread() {
    release_host_context(&g_main);
#if !defined(_WIN32) && !defined(__ANDROID__)
    if (g_main.host_stack && g_main.host_stack != MAP_FAILED) {
        munmap(g_main.host_stack, kEntryStackBytes);
    }
    g_main.host_stack = nullptr;
    g_main.watch.drop();
#endif
    g_main.ctx = nullptr;
}
} // namespace

/** Makes the host fiber, worker or context that runs the thread. False when the host refuses. */
bool kern::create_host_context(Thread *t) {
#if defined(_WIN32)
    t->fiber = CreateFiberEx(0, host_stack_bytes(t), FIBER_FLAG_FLOAT_SWITCH, fiber_entry, t);
    return t->fiber != nullptr;
#elif defined(__ANDROID__)
    t->worker = std::thread([t] {
        // A guest thread of Android runs the game as the main thread does elsewhere.
        const dfs::sys::ThreadRole role(dfs::sys::kMainRole);
        try {
            t->wait();
            const uint64_t p = pointer_token(t);
            guarded_thread_main(unsigned(p), unsigned(p >> kHalfPointerBits));
        } catch (Thread::Stopped &) {
            return;
        }
    });
    return true;
#else
    if (!t->host_stack) {
        t->host_stack = mmap(nullptr, host_stack_bytes(t), PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    }
    if (t->host_stack == MAP_FAILED) {
        t->host_stack = nullptr;
        return false;
    }
    t->watch.make();
    getcontext(&t->uc);
    t->uc.uc_stack.ss_sp = t->host_stack;
    t->uc.uc_stack.ss_size = host_stack_bytes(t);
    t->uc.uc_link = nullptr;
    const uint64_t p = pointer_token(t);
    makecontext(&t->uc, (void (*)())guarded_thread_main, 2, (unsigned)(p & kLowWordMask),
                (unsigned)(p >> kHalfPointerBits));
    return true;
#endif
}

void k_set_core(const GuestCore &core) {
    g_core = core;
}

void k_start(R5900Context *ctx, game_native_fn entry) {
    end_entry_thread();
    g_entry = entry;
    g_ended = g_granted = false;
    g_main.id = 1;
    g_main.prio = 1;
    g_main.state = T_RUN;
    g_main.nested = 0;
    g_main.inner = nullptr;
    g_main.resume_from = Resume::InPlace;
    g_main.entry = ctx->pc;
    g_main.ctx = ctx;
    g_threads[1] = &g_main;
    g_cur = &g_main;
    if (!create_host_context(&g_main)) {
        shim_missing("no host context for the entry thread");
    }
}

bool k_alive() {
    return g_cur != nullptr && !g_ended;
}

bool k_flat() {
    if (!g_core.resume) {
        return false;
    }
    return std::all_of(g_threads.begin(), g_threads.end(), [](const auto &row) {
        return row.second->state == T_DORMANT || row.second->nested == 0;
    });
}

bool k_stepped() {
    return !g_realtime;
}

void k_run_field(bool silent) {
    g_silent = silent;
    g_granted = g_hosted = true;
    pass_cpu(&g_host, g_cur);
    g_hosted = false;
    if (worker_error) {
        std::rethrow_exception(std::exchange(worker_error, nullptr));
    }
}

namespace {
/** Moves the registers of one thread. */
void walk_context(dfs::guest::StateIo &io, R5900Context &c) {
    io.raw(c.r);
    fields(io, c.pc, c.insn_count, c.hi, c.lo, c.hi1, c.lo1, c.sa);
    io.raw(c.vu0_vf);
    fields(io, c.vi, c.vu0_q, c.vu0_p, c.vu0_i);
    io.raw(c.vu0_r);
    io.raw(c.vu0_acc);
    fields(io, c.vu0_status, c.vu0_mac_flags, c.vu0_clip_flags, c.vu0_clip_flags2, c.vu0_cmsar0,
           c.vu0_cmsar1, c.vu0_cmsar2, c.vu0_cmsar3, c.vu0_vpu_stat, c.vu0_vpu_stat2,
           c.vu0_vpu_stat3, c.vu0_vpu_stat4, c.vu0_tpc, c.vu0_tpc2, c.vu0_fbrst, c.vu0_fbrst2,
           c.vu0_fbrst3, c.vu0_fbrst4, c.vu0_itop, c.vu0_top, c.vu0_info, c.vu0_xitop, c.vu0_pc,
           c.vu0_cf);
    fields(io, c.cop0_index, c.cop0_random, c.cop0_entrylo0, c.cop0_entrylo1, c.cop0_context,
           c.cop0_pagemask, c.cop0_wired, c.cop0_badvaddr, c.cop0_count, c.cop0_entryhi,
           c.cop0_compare, c.cop0_status, c.cop0_cause, c.cop0_epc, c.cop0_prid, c.cop0_config,
           c.cop0_badpaddr, c.cop0_debug, c.cop0_perf, c.cop0_taglo, c.cop0_taghi, c.cop0_errorepc);
    fields(io, c.llbit, c.lladdr, c.in_delay_slot, c.branch_pc, c.cop2_ccr, c.f, c.f_acc, c.fcr31);
}

/** Moves one thread and, on a load, gives it a host context that goes on from the state. */
void walk_thread(dfs::guest::StateIo &io, Thread &t, int current) {
    fields(io, t.state, t.prio, t.wakeups, t.wait_sema, t.suspended, t.entry, t.stack, t.stack_size,
           t.gp, t.attr, t.arg, t.seq);
    bool registers = t.ctx != nullptr;
    io.value(registers);
    if (io.loading() && registers && !t.ctx) {
        t.ctx = new R5900Context();
    }
    if (registers && t.ctx) {
        walk_context(io, *t.ctx);
    }
    if (!io.loading()) {
        return;
    }
    // The old host stack ends first, because its frames still name registers and count themselves.
    release_host_context(&t);
    t.nested = 0;
    t.inner = nullptr;
    t.resume_from = t.id == current ? Resume::AtBoundary : Resume::AtPc;
    if (t.state != T_DORMANT && !create_host_context(&t)) {
        shim_missing("no host context for a loaded thread");
    }
}

/** Moves the thread table. A load drops the threads that the state does not have. */
void walk_threads(dfs::guest::StateIo &io) {
    int current = g_cur ? g_cur->id : 0;
    auto count = static_cast<uint32_t>(g_threads.size());
    fields(io, current, count);
    if (!io.loading()) {
        for (auto &[id, t] : g_threads) {
            int key = id;
            io.value(key);
            walk_thread(io, *t, current);
        }
        return;
    }
    std::map<int, Thread *> kept;
    for (uint32_t i = 0; i < count && io.ok(); ++i) {
        int id = 0;
        io.value(id);
        const auto known = g_threads.find(id);
        Thread *t = known == g_threads.end() ? new Thread() : known->second;
        t->id = id;
        kept[id] = t;
        walk_thread(io, *t, current);
    }
    for (auto &[id, t] : g_threads) {
        if (!kept.count(id) && t != &g_main) {
            delete t;
        }
    }
    g_threads = std::move(kept);
    g_cur = g_threads.count(current) ? g_threads[current] : &g_main;
}

/** Moves one registered interrupt handler. */
void walk_handler(dfs::guest::StateIo &io, Handler &h) {
    fields(io, h.id, h.fn, h.arg, h.gp);
}
} // namespace

void walk_kernel(dfs::guest::StateIo &io) {
    walk_threads(io);
    dfs::guest::walk_map(io, g_semas, [](dfs::guest::StateIo &at, Sema &s) {
        fields(at, s.count, s.max, s.attr);
        dfs::guest::walk_list(at, s.waiters,
                              [](dfs::guest::StateIo &in, int &id) { in.value(id); });
    });
    dfs::guest::walk_list(io, g_alarms, [](dfs::guest::StateIo &at, Alarm &a) {
        fields(at, a.id, a.at, a.handler, a.arg, a.ticks);
    });
    for (uint32_t i = 0; i < kHandlerSlots; ++i) {
        dfs::guest::walk_list(io, g_intc[i], walk_handler);
        dfs::guest::walk_list(io, g_dmac[i], walk_handler);
    }
    dfs::guest::walk_map(io, g_handler_cause,
                         [](dfs::guest::StateIo &at, int &cause) { at.value(cause); });
    fields(io, g_next_thread, g_next_sema, g_next_alarm, g_next_handler, g_seq, g_front_seq, g_mask,
           g_dmac_en, g_stat, g_pending_intc, g_pending_dmac, g_gp_default, g_skip, g_ck,
           g_next_vblank, g_next_vbloff, g_vblanks, g_tick_rate.ticks, g_tick_rate.period_ns,
           g_flat_tries);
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
    end_entry_thread();
    g_cur = nullptr;
#ifdef _WIN32
    timeEndPeriod(1);
    ConvertFiberToThread();
#endif
}

/** Resets the clock and the scheduler and makes the entry thread the running one. */
void k_init() {
    worker_error = nullptr;
    g_host_menu_ns = 0;
    const auto &diag = dfs::sys::diagnostics();
    g_frame_stats = diag.telemetry_fields > 0;
    g_frame_stats_limit = diag.telemetry_fields;
    dfs::sys::telemetry_counters() = {};
    dfs::sys::telemetry_counters().on = g_frame_stats;
    g_telemetry = dfs::sys::FrameTelemetry(dfs::sys::tick_ns(g_tick_rate));
    g_sim_clock.restart();
    g_realtime = diag.realtime;
    gs_lockstep(!g_realtime);
#ifdef _WIN32
    timeBeginPeriod(1);
    g_host.fiber = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
    if (!g_host.fiber)
        shim_missing("Cannot initialize guest scheduler");
#endif
    g_main.id = 1;
    g_main.prio = 1;
    g_main.state = T_RUN;
    g_main.ctx = nullptr; // the boot code gives the context at the first trap
    g_main.inner = nullptr;
    g_threads[1] = &g_main;
    g_cur = &g_main;
}
