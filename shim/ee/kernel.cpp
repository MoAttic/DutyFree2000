// SPDX-License-Identifier: GPL-3.0-or-later
// The shim's kernel (group one of RECOMP.md): cooperative threads with priorities, semaphores,
// alarms and the interrupt handlers. Every guest thread has its own host stack. Interrupts run at
// checkpoints, which the generated code reaches on each backward branch. The clock is the host
// clock plus the time skipped while every thread waited, so a headless run never sleeps unless
// TS_REALTIME is set.
#include "sys/sys_diagnostics.h"
#include "sys/sys_frame.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <time.h>
#if defined(_WIN32)
#include <windows.h>

#include <mmsystem.h>
#elif defined(__ANDROID__)
#include <semaphore>
#include <thread>
#else
#include <sys/mman.h>
#include <ucontext.h>
#endif
#include "client/snd_public.h"
#include "gs/gs_queue.h"
#include "shim.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <map>
#include <vector>

static game_native_fn guest_handler(uint32_t t) {
    if (!(t & 3) && t >= g_ps2RecompiledFunctionTableBase && t < g_ps2RecompiledFunctionTableEnd) {
        if (auto fn = game_promote_lookup(t))
            return fn;
        if (auto fn = g_ps2RecompiledFunctionTable[(t - g_ps2RecompiledFunctionTableBase) >> 2])
            return fn;
    }
    shim_missing("Invalid guest callback " + std::to_string(t));
}

namespace {
enum { T_DORMANT, T_READY, T_RUN, T_WAIT_SEMA, T_SLEEP, T_SUSPEND };

struct Thread {
    int id = 0, state = T_DORMANT, prio = 0, wakeups = 0, wait_sema = 0;
    bool suspended = false;
    uint32_t entry = 0, stack = 0, stack_size = 0, gp = 0, attr = 0, arg = 0;
    int64_t seq = 0;
    R5900Context *ctx = nullptr;
#if defined(_WIN32)
    void *fiber = nullptr;
#elif defined(__ANDROID__)
    // Bionic has no swapcontext. Only the thread holding the scheduler token runs.
    std::binary_semaphore resume{0};
    std::thread worker;
    bool stop = false;
    struct Stopped {};
    void wait() {
        resume.acquire();
        if (stop)
            throw Stopped{};
    }
    void retire() {
        if (!worker.joinable())
            return;
        stop = true;
        resume.release();
        worker.join();
        stop = false;
    }
#else
    ucontext_t uc;
    void *host_stack = nullptr;
#endif
    ~Thread() {
        if (id == 1)
            return; // The entry thread borrows its context.
#if defined(_WIN32)
        if (fiber)
            DeleteFiber(fiber);
#elif defined(__ANDROID__)
        retire();
#else
        if (host_stack && host_stack != MAP_FAILED)
            munmap(host_stack, 8u << 20);
#endif
        delete ctx;
    }
};
struct Sema {
    int count = 0, max = 0;
    std::deque<int> waiters;
    uint32_t attr = 0;
};
struct Alarm {
    int id;
    uint64_t at;
    uint32_t handler, arg, ticks;
};
struct Handler {
    int id;
    uint32_t fn, arg, gp;
};

std::map<int, Thread *> g_threads;
std::map<int, Sema> g_semas;
std::vector<Alarm> g_alarms;
std::vector<Handler> g_intc[16], g_dmac[16];
std::map<int, int> g_handler_cause;
Thread *g_cur = nullptr;
Thread g_main;
#if defined(_WIN32) || defined(__ANDROID__)
std::exception_ptr worker_error;
#endif
int g_next_thread = 2, g_next_sema = 1, g_next_alarm = 1, g_next_handler = 1;
int64_t g_seq = 0, g_front = 0;
uint64_t g_skip = 0, g_ck = 0;
uint32_t g_stat = 0, g_mask = 0, g_pending_intc = 0, g_pending_dmac = 0, g_dmac_en = 0;
uint32_t g_gp_default = 0;
uint64_t g_next_vblank = 0, g_next_vbloff = 0, g_vblanks = 0;
uint64_t g_host_menu_ns = 0;
bool g_in_irq = false, g_realtime = false, g_frame_stats = false;
uint64_t g_frame_stats_limit = 0;
dfs::sys::FrameProfile g_profile;
dfs::sys::FrameTelemetry g_telemetry(16683333);
dfs::sys::VblankClock g_vclock(16683333, 2);
uint64_t g_vblank_ns = 16683333; // 59.94 Hz NTSC default; SetGsCrt switches PAL to 20000000 (50 Hz)
const uint64_t ALARM_TICK_NS = 63552; // one tick is one horizontal line, 15734 per second
} // namespace

void (*k_vblank_hook)() = nullptr;
void k_exclude_host_menu_time(uint64_t ns) {
    g_host_menu_ns += ns;
    if (dfs::sys::telemetry_counters().on)
        dfs::sys::telemetry_counters().excluded_ns += ns;
}
void k_set_vblank_ns(uint64_t ns) {
    if (ns) {
        g_vblank_ns = ns;
        g_vclock.set_period(ns);
        g_telemetry.set_period(ns);
    }
}

static void report_frames() {
    g_profile.report(stderr, "vblank");
    g_telemetry.report(stderr);
    const AudioStats &audio = audio_stats();
    std::fprintf(stderr, "telemetry: audio host_open=%d underruns=%llu queued=%llu played=%llu\n",
                 audio.host_open, (unsigned long long)audio.host_underruns,
                 (unsigned long long)audio.host_frames_queued,
                 (unsigned long long)audio.host_frames_played);
}

// The clock of the program. With TS_REALTIME it is the host clock. Without it the clock is the work
// done: each backward branch, each call and each pair of the VU1 costs a fixed time, so a slow host
// does not make the program's own timeouts fire, and the run is the same each time.
uint64_t k_now_ns() {
    if (g_realtime) {
        return dfs::sys::monotonic_ns() + g_skip - g_host_menu_ns;
    }
    extern uint64_t shim_work_ns();
    return shim_work_ns() + g_skip;
}
uint32_t k_intc_stat() {
    return g_stat;
}
void k_intc_stat_write(uint32_t v) {
    g_stat &= ~v;
}
uint32_t k_intc_mask() {
    return g_mask;
}
void k_intc_mask_write(uint32_t v) {
    g_mask ^= (v & 0x7FFF);
}
uint64_t k_vblank_count() {
    return g_vblanks;
}
void k_intc_raise(int cause) {
    g_stat |= 1u << cause;
    g_pending_intc |= 1u << cause;
}
void k_dmac_raise(int ch) {
    g_pending_dmac |= 1u << ch;
}

static uint32_t gpr(R5900Context *c, int r) {
    return (uint32_t)_mm_cvtsi128_si32(c->r[r]);
}
static void setr(R5900Context *c, int r, uint32_t v) {
    c->r[r] = _mm_cvtsi64_si128((int64_t)(int32_t)v);
}

void k_call_guest(uint32_t addr, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    R5900Context hc;
    R5900Context *cc = g_cur ? g_cur->ctx : nullptr;
    uint32_t sp = cc ? gpr(cc, 29) - 0x400 : 0x01FFE000;
    setr(&hc, 29, sp & ~0xFu);
    setr(&hc, 28, cc ? gpr(cc, 28) : g_gp_default);
    setr(&hc, 4, a0);
    setr(&hc, 5, a1);
    setr(&hc, 6, a2);
    setr(&hc, 7, a3);
    setr(&hc, 31, 0);
    uint32_t t = addr & 0x1FFFFFFFu;
    hc.pc = addr;
    guest_handler(t)(g_ram, &hc, g_rt);
}

// ---- scheduling ----
static Thread *best_ready(bool include_cur) {
    Thread *b = nullptr;
    for (auto &kv : g_threads) {
        Thread *t = kv.second;
        if (t->state != T_READY && !(include_cur && t == g_cur && t->state == T_RUN))
            continue;
        if (!b || t->prio < b->prio || (t->prio == b->prio && t->seq < b->seq))
            b = t;
    }
    return b;
}
static void deliver();
static void switch_to(Thread *t) {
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
// The current thread keeps the cpu unless a thread of a better priority is ready.
static void preempt() {
    if (g_in_irq)
        return;
    Thread *b = best_ready(true);
    if (b && b != g_cur && b->prio < g_cur->prio) {
        g_cur->state = T_READY;
        g_cur->seq = --g_front;
        switch_to(b);
    }
}
static inline void wait_if_paused() {
#ifdef __ANDROID__
    if (uint64_t paused = dfs::sys::android_wait_resumed())
        k_exclude_host_menu_time(paused);
#endif
}

// How long an idle wait sleeps before it looks for a GS interrupt, in nanoseconds.
static constexpr uint64_t kIdleSliceNs = 1'000'000;
// How many checkpoints pass between looks for a GS interrupt, as a mask of the low bits.
static constexpr uint64_t kGsPollMask = 0xFF;

/**
 * Sleeps until the deadline in slices, so a GS interrupt from the raster thread wakes the guest
 * within a millisecond instead of at the next field.
 */
static void idle_with_gs_wake(uint64_t until) {
    for (uint64_t at = dfs::sys::monotonic_ns(); at < until; at = dfs::sys::monotonic_ns()) {
        dfs::sys::idle_until(std::min(until, at + kIdleSliceNs));
        if (dfs::gs::take_interrupts()) {
            k_intc_raise(0);
            break;
        }
    }
}

// The current thread has blocked: run another one, idling the clock when none is ready.
static void block_cur() {
    for (int spin = 0;; ++spin) {
        wait_if_paused();
        deliver();
        Thread *b = best_ready(false);
        if (b) {
            switch_to(b);
            return;
        }
        // nobody is ready: skip to the next event
        uint64_t next = g_next_vblank;
        if (g_next_vbloff && g_next_vbloff < next)
            next = g_next_vbloff;
        for (auto &a : g_alarms)
            if (a.at < next)
                next = a.at;
        uint64_t now = k_now_ns();
        if (next > now) {
            if (g_realtime) {
                auto &telemetry = dfs::sys::telemetry_counters();
                const uint64_t idle_start = telemetry.on ? dfs::sys::monotonic_ns() : 0;
                struct IdleTime {
                    dfs::sys::TelemetryCounters &counters;
                    uint64_t start;
                    ~IdleTime() {
                        if (start)
                            counters.idle_ns += dfs::sys::monotonic_ns() - start;
                    }
                } idle{telemetry, idle_start};
                // The guest clock here is the host clock plus offsets that do not move during the
                // wait.
                idle_with_gs_wake(dfs::sys::monotonic_ns() + (next - now));
            } else {
                g_skip += next - now;
            }
        }
        if (spin > 3000) {
            for (auto &kv : g_threads) {
                Thread *t = kv.second;
                std::fprintf(stderr,
                             "thread %d entry 0x%08x prio %d state %d sema %d wakeups %d pc 0x%08x "
                             "ra 0x%08x sp 0x%08x\n",
                             t->id, t->entry, t->prio, t->state, t->wait_sema, t->wakeups,
                             t->ctx ? t->ctx->pc : 0, t->ctx ? gpr(t->ctx, 31) : 0,
                             t->ctx ? gpr(t->ctx, 29) : 0);
            }
            for (auto &kv : g_semas)
                std::fprintf(stderr, "sema %d count %d max %d waiters %zu\n", kv.first,
                             kv.second.count, kv.second.max, kv.second.waiters.size());
            shim_missing("deadlock: every thread waits and no event comes");
        }
    }
}
static void wake(Thread *t) {
    t->state = T_READY;
    t->seq = ++g_seq;
}

/**
 * Packs the thread pointer into 64 bits, which hold a pointer on 32 bit and on 64 bit hosts. The
 * halves travel through the two unsigned arguments of makecontext.
 */
static uint64_t thread_token(const Thread *t) {
    return reinterpret_cast<uintptr_t>(t);
}

static void thread_main(unsigned lo, unsigned hi) {
    const uint64_t token = (static_cast<uint64_t>(hi) << 32) | lo;
    Thread *t = reinterpret_cast<Thread *>(static_cast<uintptr_t>(token));
    uint32_t a = t->entry & 0x1FFFFFFFu;
    t->ctx->pc = t->entry;
    auto fn = guest_handler(a);
    fn(g_ram, t->ctx, g_rt);
    // the thread returned: it exits
    t->state = T_DORMANT;
    block_cur();
    shim_missing("a dormant thread was resumed");
}

#if defined(_WIN32)
/** The entry of a guest thread fiber, which Windows calls with the stdcall convention. */
static VOID WINAPI fiber_main(void *data) {
    const uint64_t token = thread_token(static_cast<const Thread *>(data));
    try {
        thread_main(static_cast<unsigned>(token), static_cast<unsigned>(token >> 32));
    } catch (...) {
        worker_error = std::current_exception();
        SwitchToFiber(g_main.fiber);
    }
}
#endif

// ---- interrupts and time ----
static void run_handlers(std::vector<Handler> &v, int cause, uint32_t addr) {
    std::vector<Handler> copy = v;
    g_in_irq = true;
    for (auto &h : copy) {
        R5900Context hc;
        R5900Context *cc = g_cur->ctx;
        setr(&hc, 29, (gpr(cc, 29) - 0x600) & ~0xFu);
        setr(&hc, 28, h.gp);
        setr(&hc, 4, cause);
        setr(&hc, 5, h.arg);
        setr(&hc, 6, addr);
        setr(&hc, 31, 0);
        uint32_t t = h.fn & 0x1FFFFFFFu;
        hc.pc = h.fn;
        guest_handler(t)(g_ram, &hc, g_rt);
    }
    g_in_irq = false;
}
/** Lets the GS interrupts the raster thread raised since the last look reach the guest as INTC 0.
 */
static void raise_gs_interrupts() {
    if (dfs::gs::take_interrupts())
        k_intc_raise(0);
}
static void deliver() {
    if (g_in_irq)
        return;
    wait_if_paused();
    raise_gs_interrupts();
    if (g_pending_dmac) {
        bool ran = false;
        while (g_pending_dmac) {
            int ch = __builtin_ctz(g_pending_dmac);
            g_pending_dmac &= ~(1u << ch);
            if (g_dmac_en & (1u << ch)) {
                run_handlers(g_dmac[ch], ch, 0);
                ran = true;
            }
        }
        // Let a completed DMA wake its waiter and cancel any timeout alarm first.
        if (ran)
            return;
    }
    uint64_t now = k_now_ns();
    if (g_next_vblank == 0)
        g_next_vblank = now + g_vblank_ns;
    if (g_next_vbloff && now >= g_next_vbloff) {
        g_next_vbloff = 0;
        k_intc_raise(3);
    }
    if (g_realtime) {
        // The guest clock is a fixed rate wall clock. A frame that was slow to draw or show owes
        // the fields it missed, up to a small bound, so the game keeps its speed whatever the
        // display costs. Only the last owed field is converted and shown.
        if (g_vclock.next() == 0)
            g_vclock.due(now);
        const uint32_t owed = g_vclock.due(now);
        g_next_vblank = g_vclock.next();
        auto &telemetry = dfs::sys::telemetry_counters();
        if (owed && telemetry.on) {
            telemetry.gs_ns += dfs::gs::take_busy_ns();
            g_telemetry.field(telemetry.take(dfs::sys::monotonic_ns(), owed));
        }
        for (uint32_t i = 0; i < owed; ++i) {
            ++g_vblanks;
            const uint64_t host_start = dfs::sys::monotonic_ns();
            gs_vblank(i + 1 == owed);
            if (k_vblank_hook)
                k_vblank_hook();
            const uint64_t audio_start = telemetry.on ? dfs::sys::monotonic_ns() : 0;
            audio_vblank();
            if (g_frame_stats) {
                const uint64_t host_end = dfs::sys::monotonic_ns();
                telemetry.present_ns += audio_start - host_start;
                telemetry.audio_ns += host_end - audio_start;
                g_profile.frame(host_start, host_end - host_start);
                if (g_vblanks % 600 == 0)
                    report_frames();
                // TS_FRAMESTATS=N with N above one ends the run after N fields, for the frame
                // timing test.
                if (g_frame_stats_limit > 1 && g_vblanks == g_frame_stats_limit) {
                    report_frames();
                    gs_stats(stderr);
                    std::fflush(stderr);
                    std::_Exit(0);
                }
            }
            k_intc_raise(2);
            g_next_vbloff = k_now_ns() + 1400000;
            // Each owed field reaches the guest as its own interrupt.
            if (i + 1 < owed) {
                while (g_pending_intc) {
                    int cause = __builtin_ctz(g_pending_intc);
                    g_pending_intc &= ~(1u << cause);
                    if (g_mask & (1u << cause))
                        run_handlers(g_intc[cause], cause, 0);
                }
            }
        }
    } else {
        while (now >= g_next_vblank) {
            g_next_vblank += g_vblank_ns;
            ++g_vblanks;
            g_next_vbloff = now + 1400000;
            gs_vblank();
            if (k_vblank_hook)
                k_vblank_hook();
            audio_vblank();
            k_intc_raise(2);
        }
    }
    if (g_next_vbloff && now >= g_next_vbloff) {
        g_next_vbloff = 0;
        k_intc_raise(3);
    }
    for (size_t i = 0; i < g_alarms.size();) {
        if (now >= g_alarms[i].at) {
            Alarm a = g_alarms[i];
            g_alarms.erase(g_alarms.begin() + i);
            g_in_irq = true;
            R5900Context hc;
            R5900Context *cc = g_cur->ctx;
            setr(&hc, 29, (gpr(cc, 29) - 0x600) & ~0xFu);
            setr(&hc, 28, gpr(cc, 28));
            setr(&hc, 4, a.id);
            setr(&hc, 5, a.ticks);
            setr(&hc, 6, a.arg);
            setr(&hc, 31, 0);
            uint32_t t = a.handler & 0x1FFFFFFFu;
            hc.pc = a.handler;
            guest_handler(t)(g_ram, &hc, g_rt);
            g_in_irq = false;
        } else
            ++i;
    }
    while (g_pending_intc) {
        int cause = __builtin_ctz(g_pending_intc);
        g_pending_intc &= ~(1u << cause);
        if (g_mask & (1u << cause))
            run_handlers(g_intc[cause], cause, 0);
    }
    while (g_pending_dmac) {
        int ch = __builtin_ctz(g_pending_dmac);
        g_pending_dmac &= ~(1u << ch);
        if (g_dmac_en & (1u << ch))
            run_handlers(g_dmac[ch], ch, 0);
    }
}
void k_checkpoint() {
    wait_if_paused();
    if ((g_ck & kGsPollMask) == kGsPollMask)
        raise_gs_interrupts();
    if ((++g_ck & 0xFF) == 0 || g_pending_intc || g_pending_dmac) {
        deliver();
        preempt();
    }
}

void k_shutdown() {
    if (dfs::gs::running())
        dfs::gs::stop();
    for (auto [id, thread] : g_threads)
        if (thread != &g_main)
            delete thread;
    g_threads.clear();
#ifdef _WIN32
    timeEndPeriod(1);
    ConvertFiberToThread();
#endif
}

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

// ---- the traps ----
static std::string base_name(const std::string &n) {
    std::string s = n;
    if (!s.empty() && s[0] == '_')
        s = s.substr(1);
    if (s.size() > 1 && s[0] == 'i' && isupper((unsigned char)s[1]))
        s = s.substr(1);
    return s;
}

static void sema_wake_one(Sema &s, int id) {
    while (s.count > 0 && !s.waiters.empty()) {
        int tid = s.waiters.front();
        s.waiters.pop_front();
        Thread *t = g_threads[tid];
        --s.count;
        wake(t);
        setr(t->ctx, 2, id);
    }
}

bool k_syscall(const std::string &raw, R5900Context *c) {
    if (!g_main.ctx)
        g_main.ctx = c;
    std::string name = base_name(raw);
    bool irq_form = raw != name && raw[0] != '_' ? true : (raw.size() > 1 && raw[1] == 'i');
    (void)irq_form;
    uint32_t a0 = gpr(c, 4), a1 = gpr(c, 5), a2 = gpr(c, 6), a3 = gpr(c, 7);
    auto ret = [&](uint32_t v) {
        setr(c, 2, v);
        return true;
    };
    if (name == "CreateThread") {
        Thread *t = new Thread();
        t->id = g_next_thread++;
        t->entry = guest::rd32(a0 + 4);
        t->stack = guest::rd32(a0 + 8);
        t->stack_size = guest::rd32(a0 + 12);
        t->gp = guest::rd32(a0 + 16);
        t->prio = (int)guest::rd32(a0 + 20);
        t->attr = guest::rd32(a0 + 28);
        t->state = T_DORMANT;
        t->ctx = new R5900Context();
        g_threads[t->id] = t;
        return ret(t->id);
    }
    if (name == "DeleteThread") {
        auto it = g_threads.find(a0);
        if (it != g_threads.end() && it->second != &g_main && it->second->state == T_DORMANT) {
            delete it->second;
            g_threads.erase(it);
        }
        return ret(0);
    }
    if (name == "StartThread") {
        auto it = g_threads.find(a0);
        if (it == g_threads.end())
            return ret((uint32_t)-1);
        Thread *t = it->second;
        if (t->state != T_DORMANT || t == &g_main)
            return ret(uint32_t(-1));
#if defined(_WIN32)
        if (t->fiber)
            DeleteFiber(t->fiber);
#elif defined(__ANDROID__)
        t->retire();
#endif
        t->arg = a1;
        delete t->ctx;
        t->ctx = new R5900Context();
        setr(t->ctx, 29, (t->stack + t->stack_size - 0x10) & ~0xFu);
        setr(t->ctx, 28, t->gp);
        setr(t->ctx, 4, a1);
        setr(t->ctx, 31, 0);
#if defined(_WIN32)
        t->fiber = CreateFiberEx(0, 8u << 20, FIBER_FLAG_FLOAT_SWITCH, fiber_main, t);
        if (!t->fiber)
            return ret(uint32_t(-1));
#elif defined(__ANDROID__)
        t->worker = std::thread([t] {
            try {
                t->wait();
                const uint64_t p = thread_token(t);
                thread_main(static_cast<unsigned>(p), static_cast<unsigned>(p >> 32));
            } catch (Thread::Stopped &) {
                return;
            } catch (...) {
                worker_error = std::current_exception();
                g_main.resume.release();
            }
        });
#else
        t->host_stack = t->host_stack ? t->host_stack
                                      : mmap(nullptr, 8u << 20, PROT_READ | PROT_WRITE,
                                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        getcontext(&t->uc);
        t->uc.uc_stack.ss_sp = t->host_stack;
        t->uc.uc_stack.ss_size = 8u << 20;
        t->uc.uc_link = nullptr;
        const uint64_t p = thread_token(t);
        makecontext(&t->uc, (void (*)())thread_main, 2, static_cast<unsigned>(p & 0xFFFFFFFFu),
                    static_cast<unsigned>(p >> 32));
#endif
        t->wakeups = 0;
        wake(t);
        setr(c, 2, t->id);
        preempt();
        return true;
    }
    if (name == "ExitThread" || name == "ExitDeleteThread") {
        g_cur->state = T_DORMANT;
        block_cur();
        shim_missing("a dormant thread was resumed");
    }
    if (name == "TerminateThread") {
        auto it = g_threads.find(a0);
        if (it != g_threads.end() && it->second != g_cur)
            it->second->state = T_DORMANT;
        return ret(0);
    }
    if (name == "DisableDispatchThread" || name == "EnableDispatchThread")
        return ret(0);
    if (name == "ChangeThreadPriority") {
        Thread *t = a0 ? g_threads[a0] : g_cur;
        if (!t)
            return ret((uint32_t)-1);
        uint32_t old = t->prio;
        t->prio = (int)a1;
        setr(c, 2, old);
        preempt();
        return true;
    }
    if (name == "RotateThreadReadyQueue") {
        int prio = (int)a0;
        std::vector<Thread *> q;
        for (auto &kv : g_threads)
            if ((kv.second->state == T_READY || kv.second->state == T_RUN) &&
                kv.second->prio == prio)
                q.push_back(kv.second);
        if (q.empty())
            return ret(0);
        for (auto *t : q)
            if (t == g_cur) {
                g_cur->state = T_READY;
                g_cur->seq = ++g_seq;
            }
        for (auto *t : q)
            if (t != g_cur && t->state == T_READY)
                t->seq = ++g_seq;
        setr(c, 2, 0);
        Thread *b = best_ready(true);
        if (b != g_cur)
            switch_to(b);
        else
            g_cur->state = T_RUN;
        return true;
    }
    if (name == "GetThreadId")
        return ret(g_cur->id);
    if (name == "ReferThreadStatus") {
        Thread *t = a0 ? g_threads[a0] : g_cur;
        if (a1 && t) {
            static const int st[] = {0x10, 2, 1, 4, 4, 8};
            for (int i = 0; i < 12; ++i)
                guest::wr32(a1 + i * 4, 0);
            guest::wr32(a1, st[t->state]);
            guest::wr32(a1 + 20, t->prio);
            guest::wr32(a1 + 24, t->prio);
        }
        return ret(t ? 0 : (uint32_t)-1);
    }
    if (name == "SleepThread") {
        if (g_cur->wakeups > 0) {
            --g_cur->wakeups;
            return ret(0);
        }
        g_cur->state = T_SLEEP;
        setr(c, 2, 0);
        block_cur();
        setr(c, 2, 0);
        return true;
    }
    if (name == "WakeupThread") {
        auto it = g_threads.find(a0);
        if (it == g_threads.end())
            return ret((uint32_t)-1);
        Thread *t = it->second;
        if (t->state == T_SLEEP)
            wake(t);
        else
            ++t->wakeups;
        setr(c, 2, 0);
        preempt();
        return true;
    }
    if (name == "CancelWakeupThread") {
        auto it = g_threads.find(a0);
        uint32_t n = 0;
        if (it != g_threads.end()) {
            n = it->second->wakeups;
            it->second->wakeups = 0;
        }
        return ret(n);
    }
    if (name == "ReleaseWaitThread") {
        auto it = g_threads.find(a0);
        if (it != g_threads.end() &&
            (it->second->state == T_SLEEP || it->second->state == T_WAIT_SEMA)) {
            setr(it->second->ctx, 2, (uint32_t)-1);
            wake(it->second);
        }
        return ret(0);
    }
    if (name == "SuspendThread" || name == "ResumeThread")
        return ret(0);
    if (name == "CreateSema") {
        int id = g_next_sema++;
        Sema &s = g_semas[id];
        s.max = (int)guest::rd32(a0 + 4);
        s.count = (int)guest::rd32(a0 + 8);
        s.attr = guest::rd32(a0 + 16);
        return ret(id);
    }
    if (name == "DeleteSema") {
        g_semas.erase(a0);
        return ret(0);
    }
    if (name == "SignalSema") {
        auto it = g_semas.find(a0);
        if (it == g_semas.end())
            return ret((uint32_t)-1);
        Sema &s = it->second;
        ++s.count;
        sema_wake_one(s, a0);
        setr(c, 2, a0);
        preempt();
        return true;
    }
    if (name == "PollSema") {
        auto it = g_semas.find(a0);
        if (it == g_semas.end())
            return ret((uint32_t)-1);
        if (it->second.count > 0) {
            --it->second.count;
            return ret(a0);
        }
        return ret((uint32_t)-1);
    }
    if (name == "WaitSema") {
        auto it = g_semas.find(a0);
        if (it == g_semas.end())
            return ret((uint32_t)-1);
        Sema &s = it->second;
        if (s.count > 0 && s.waiters.empty()) {
            --s.count;
            return ret(a0);
        }
        g_cur->state = T_WAIT_SEMA;
        g_cur->wait_sema = a0;
        s.waiters.push_back(g_cur->id);
        block_cur();
        return true; // the signaller set v0
    }
    if (name == "ReferSemaStatus") {
        auto it = g_semas.find(a0);
        if (it == g_semas.end())
            return ret((uint32_t)-1);
        if (a1) {
            guest::wr32(a1, it->second.count);
            guest::wr32(a1 + 4, it->second.max);
            guest::wr32(a1 + 8, it->second.count);
            guest::wr32(a1 + 12, (uint32_t)it->second.waiters.size());
        }
        return ret(0);
    }
    if (name == "SetAlarm") { // a0 ticks, a1 handler, a2 argument
        Alarm al;
        al.id = g_next_alarm++;
        al.ticks = a0;
        al.at = k_now_ns() + (uint64_t)a0 * ALARM_TICK_NS;
        al.handler = a1;
        al.arg = a2;
        g_alarms.push_back(al);
        return ret(al.id);
    }
    if (name == "ReleaseAlarm") {
        for (size_t i = 0; i < g_alarms.size(); ++i)
            if ((uint32_t)g_alarms[i].id == a0) {
                g_alarms.erase(g_alarms.begin() + i);
                return ret(a0);
            }
        return ret((uint32_t)-1);
    }
    if (name == "AddIntcHandler" || name == "AddIntcHandler2") { // cause, handler, next, arg
        Handler h{g_next_handler++, a1, a3, gpr(c, 28)};
        if (a0 < 16)
            g_intc[a0].push_back(h);
        g_handler_cause[h.id] = (int)a0;
        return ret(h.id);
    }
    if (name == "AddDmacHandler" || name == "AddDmacHandler2") {
        Handler h{g_next_handler++, a1, a3, gpr(c, 28)};
        if (a0 < 16)
            g_dmac[a0].push_back(h);
        g_handler_cause[h.id] = 100 + (int)a0;
        return ret(h.id);
    }
    if (name == "RemoveIntcHandler") {
        for (auto &v : g_intc[a0 & 15])
            if ((uint32_t)v.id == a1) {
                v.fn = 0;
            }
        auto &v = g_intc[a0 & 15];
        for (size_t i = 0; i < v.size();)
            if (!v[i].fn)
                v.erase(v.begin() + i);
            else
                ++i;
        return ret(0);
    }
    if (name == "RemoveDmacHandler") {
        auto &v = g_dmac[a0 & 15];
        for (size_t i = 0; i < v.size();)
            if ((uint32_t)v[i].id == a1)
                v.erase(v.begin() + i);
            else
                ++i;
        return ret(0);
    }
    if (name == "EnableIntc") {
        g_mask |= 1u << (a0 & 31);
        return ret(1);
    }
    if (name == "DisableIntc") {
        g_mask &= ~(1u << (a0 & 31));
        return ret(1);
    }
    if (name == "EnableDmac") {
        g_dmac_en |= 1u << (a0 & 31);
        return ret(1);
    }
    if (name == "DisableDmac") {
        g_dmac_en &= ~(1u << (a0 & 31));
        return ret(1);
    }
    if (name == "EnableIntcHandler" || name == "EnableDmacHandler") {
        if (name == "EnableDmacHandler")
            g_dmac_en |= 1u << (a0 & 31);
        else
            g_mask |= 1u << (a0 & 31);
        return ret(0);
    }
    if (name == "DisableIntcHandler" || name == "DisableDmacHandler") {
        if (name == "DisableDmacHandler")
            g_dmac_en &= ~(1u << (a0 & 31));
        else
            g_mask &= ~(1u << (a0 & 31));
        return ret(0);
    }
    (void)a2;
    (void)a3;
    return false;
}
