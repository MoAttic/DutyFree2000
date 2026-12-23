// SPDX-License-Identifier: GPL-3.0-or-later
// The kernel traps of the guest: threads, semaphores, alarms and interrupt handler calls. Each trap
// is one small function found by name in one table. The scheduler and the clock are in kernel.cpp.
#include "ee/kernel_state.h"
#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>

using namespace kern;

namespace {

/** The context and the four argument registers of one trap call. */
struct TrapCall {
    R5900Context *c;
    uint32_t a0, a1, a2, a3;
};

/** A trap function returns true when it served the call. */
using TrapFn = bool (*)(TrapCall &);

/** The result that every trap uses to report a failure. */
constexpr uint32_t kTrapError = static_cast<uint32_t>(-1);
/** Bytes of one 32 bit word in a guest structure. */
constexpr uint32_t kWordBytes = 4;
/** Offset of the entry address in the thread parameter block. */
constexpr uint32_t kThreadEntryOffset = 4;
/** Offset of the stack address in the thread parameter block. */
constexpr uint32_t kThreadStackOffset = 8;
/** Offset of the stack size in the thread parameter block. */
constexpr uint32_t kThreadStackSizeOffset = 12;
/** Offset of the global pointer in the thread parameter block. */
constexpr uint32_t kThreadGpOffset = 16;
/** Offset of the priority in the thread parameter block. */
constexpr uint32_t kThreadPrioOffset = 20;
/** Offset of the attribute word in the thread parameter block. */
constexpr uint32_t kThreadAttrOffset = 28;
/** Bytes kept free at the top of a new thread stack. */
constexpr uint32_t kStackReserveBytes = 0x10;
/** Count of words in the thread status block. */
constexpr uint32_t kStatusWords = 12;
/** Offset of the priority in the thread status block. */
constexpr uint32_t kStatusPrioOffset = 20;
/** Offset of the initial priority in the thread status block. */
constexpr uint32_t kStatusInitPrioOffset = 24;
/** Status code the guest sees for each scheduling state, in the order of the states. */
constexpr int kStatusCodes[] = {0x10, 2, 1, 4, 4, 8};
/** Offset of the maximum count in the semaphore parameter block. */
constexpr uint32_t kSemaMaxOffset = 4;
/** Offset of the initial count in the semaphore parameter block. */
constexpr uint32_t kSemaCountOffset = 8;
/** Offset of the attribute word in the semaphore parameter block. */
constexpr uint32_t kSemaAttrOffset = 16;
/** Offset of the maximum count in the semaphore status block. */
constexpr uint32_t kSemaStatMaxOffset = 4;
/** Offset of the initial count in the semaphore status block. */
constexpr uint32_t kSemaStatInitOffset = 8;
/** Offset of the waiter count in the semaphore status block. */
constexpr uint32_t kSemaStatWaitersOffset = 12;
/** Offset added to a DMA channel to tell its cause apart from an interrupt cause. */
constexpr int kDmacCauseBase = 100;
/** Low word of a thread pointer, as it is passed to the thread entry. */
[[maybe_unused]] constexpr uintptr_t kLowWordMask = 0xFFFFFFFFu;

/** Writes a trap result into the first result register and reports the trap served. */
bool ret(TrapCall &t, uint32_t v) {
    setr(t.c, 2, v);
    return true;
}

/** Strips the interrupt and underscore decoration that the library adds to a trap name. */
std::string base_name(const std::string &n) {
    std::string s = n;
    if (!s.empty() && s[0] == '_') {
        s = s.substr(1);
    }
    if (s.size() > 1 && s[0] == 'i' && isupper((unsigned char)s[1])) {
        s = s.substr(1);
    }
    return s;
}

/** Finds a thread by id, where zero means the running thread. Null when the id is unknown. */
Thread *find_thread(uint32_t id) {
    if (!id) {
        return g_cur;
    }
    auto it = g_threads.find((int)id);
    return it == g_threads.end() ? nullptr : it->second;
}

/** Hands signalled counts of a semaphore to the threads that wait on it, oldest first. */
void sema_wake_one(Sema &s, int id) {
    while (s.count > 0 && !s.waiters.empty()) {
        int tid = s.waiters.front();
        s.waiters.pop_front();
        Thread *t = g_threads[tid];
        --s.count;
        wake(t);
        setr(t->ctx, 2, (uint32_t)id);
    }
}

/** Creates a dormant thread from the parameter block of the guest. */
bool trap_create_thread(TrapCall &t) {
    Thread *th = new Thread();
    th->id = g_next_thread++;
    th->entry = guest::rd32(t.a0 + kThreadEntryOffset);
    th->stack = guest::rd32(t.a0 + kThreadStackOffset);
    th->stack_size = guest::rd32(t.a0 + kThreadStackSizeOffset);
    th->gp = guest::rd32(t.a0 + kThreadGpOffset);
    th->prio = (int)guest::rd32(t.a0 + kThreadPrioOffset);
    th->attr = guest::rd32(t.a0 + kThreadAttrOffset);
    th->state = T_DORMANT;
    th->ctx = new R5900Context();
    g_threads[th->id] = th;
    return ret(t, (uint32_t)th->id);
}

/** Deletes a dormant thread other than the entry thread. */
bool trap_delete_thread(TrapCall &t) {
    auto it = g_threads.find((int)t.a0);
    if (it != g_threads.end() && it->second != &g_main && it->second->state == T_DORMANT) {
        delete it->second;
        g_threads.erase(it);
    }
    return ret(t, 0);
}

/** Frees the host context that a finished run of the thread left behind. */
void release_host_context([[maybe_unused]] Thread *t) {
#if defined(_WIN32)
    if (t->fiber)
        DeleteFiber(t->fiber);
#elif defined(__ANDROID__)
    t->retire();
#endif
}

/** Gives a thread a fresh guest register block with its stack, global pointer and argument. */
void build_guest_context(Thread *t, uint32_t arg) {
    t->arg = arg;
    delete t->ctx;
    t->ctx = new R5900Context();
    setr(t->ctx, kRegSp, (t->stack + t->stack_size - kStackReserveBytes) & kStackAlignMask);
    setr(t->ctx, kRegGp, t->gp);
    setr(t->ctx, kRegA0, arg);
    setr(t->ctx, kRegRa, 0);
}

#if defined(_WIN32)
/** The entry of a thread fiber. Windows names the calling convention of a fiber start routine,
 *  which differs from the C++ default on 32-bit x86, so a lambda cannot stand in for it. */
void WINAPI fiber_entry(void *data) {
    const uint64_t p = pointer_token(data);
    try {
        thread_main(unsigned(p), unsigned(p >> kHalfPointerBits));
    } catch (...) {
        worker_error = std::current_exception();
        SwitchToFiber(g_main.fiber);
    }
}
#endif

/** Makes the host fiber, worker or context that runs the thread. False when the host refuses. */
bool create_host_context(Thread *t) {
#if defined(_WIN32)
    t->fiber = CreateFiberEx(0, kHostStackBytes, FIBER_FLAG_FLOAT_SWITCH, fiber_entry, t);
    return t->fiber != nullptr;
#elif defined(__ANDROID__)
    t->worker = std::thread([t] {
        try {
            t->wait();
            const uint64_t p = pointer_token(t);
            thread_main(unsigned(p), unsigned(p >> kHalfPointerBits));
        } catch (Thread::Stopped &) {
            return;
        } catch (...) {
            worker_error = std::current_exception();
            g_main.resume.release();
        }
    });
    return true;
#else
    t->host_stack = t->host_stack ? t->host_stack
                                  : mmap(nullptr, kHostStackBytes, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    getcontext(&t->uc);
    t->uc.uc_stack.ss_sp = t->host_stack;
    t->uc.uc_stack.ss_size = kHostStackBytes;
    t->uc.uc_link = nullptr;
    const uint64_t p = pointer_token(t);
    makecontext(&t->uc, (void (*)())thread_main, 2, (unsigned)(p & kLowWordMask),
                (unsigned)(p >> kHalfPointerBits));
    return true;
#endif
}

/** Starts a dormant thread with its argument and lets a better priority thread run first. */
bool trap_start_thread(TrapCall &t) {
    auto it = g_threads.find((int)t.a0);
    if (it == g_threads.end()) {
        return ret(t, kTrapError);
    }
    Thread *th = it->second;
    if (th->state != T_DORMANT || th == &g_main) {
        return ret(t, kTrapError);
    }
    release_host_context(th);
    build_guest_context(th, t.a1);
    if (!create_host_context(th)) {
        return ret(t, kTrapError);
    }
    th->wakeups = 0;
    wake(th);
    setr(t.c, 2, (uint32_t)th->id);
    preempt();
    return true;
}

/** Ends the running thread, which never returns to the guest. */
bool trap_exit_thread(TrapCall &) {
    g_cur->state = T_DORMANT;
    block_cur();
    shim_missing("a dormant thread was resumed");
}

/** Forces another thread dormant. */
bool trap_terminate_thread(TrapCall &t) {
    auto it = g_threads.find((int)t.a0);
    if (it != g_threads.end() && it->second != g_cur) {
        it->second->state = T_DORMANT;
    }
    return ret(t, 0);
}

/** Answers success for the calls that the cooperative scheduler has no use for. */
bool trap_ignored(TrapCall &t) {
    return ret(t, 0);
}

/** Changes a thread priority and returns the old one. */
bool trap_change_priority(TrapCall &t) {
    Thread *th = find_thread(t.a0);
    if (!th) {
        return ret(t, kTrapError);
    }
    uint32_t old = (uint32_t)th->prio;
    th->prio = (int)t.a1;
    setr(t.c, 2, old);
    preempt();
    return true;
}

/** Moves the ready threads of one priority behind each other so the next one runs. */
bool trap_rotate_ready_queue(TrapCall &t) {
    int prio = (int)t.a0;
    std::vector<Thread *> q;
    for (auto &kv : g_threads) {
        if ((kv.second->state == T_READY || kv.second->state == T_RUN) && kv.second->prio == prio) {
            q.push_back(kv.second);
        }
    }
    if (q.empty()) {
        return ret(t, 0);
    }
    if (std::find(q.begin(), q.end(), g_cur) != q.end()) {
        g_cur->state = T_READY;
        g_cur->seq = ++g_seq;
    }
    for (auto *th : q) {
        if (th != g_cur && th->state == T_READY) {
            th->seq = ++g_seq;
        }
    }
    setr(t.c, 2, 0);
    Thread *b = best_ready(true);
    if (b != g_cur) {
        switch_to(b);
    } else {
        g_cur->state = T_RUN;
    }
    return true;
}

/** Returns the id of the running thread. */
bool trap_get_thread_id(TrapCall &t) {
    return ret(t, (uint32_t)g_cur->id);
}

/** Fills the status block of a thread with its state and priority. */
bool trap_refer_thread_status(TrapCall &t) {
    Thread *th = find_thread(t.a0);
    if (t.a1 && th) {
        for (uint32_t i = 0; i < kStatusWords; ++i) {
            guest::wr32(t.a1 + i * kWordBytes, 0);
        }
        guest::wr32(t.a1, (uint32_t)kStatusCodes[th->state]);
        guest::wr32(t.a1 + kStatusPrioOffset, (uint32_t)th->prio);
        guest::wr32(t.a1 + kStatusInitPrioOffset, (uint32_t)th->prio);
    }
    return ret(t, th ? 0 : kTrapError);
}

/** Puts the running thread to sleep unless a wakeup is already stored. */
bool trap_sleep_thread(TrapCall &t) {
    if (g_cur->wakeups > 0) {
        --g_cur->wakeups;
        return ret(t, 0);
    }
    g_cur->state = T_SLEEP;
    setr(t.c, 2, 0);
    block_cur();
    setr(t.c, 2, 0);
    return true;
}

/** Wakes a sleeping thread, or stores the wakeup for its next sleep. */
bool trap_wakeup_thread(TrapCall &t) {
    auto it = g_threads.find((int)t.a0);
    if (it == g_threads.end()) {
        return ret(t, kTrapError);
    }
    Thread *th = it->second;
    if (th->state == T_SLEEP) {
        wake(th);
    } else {
        ++th->wakeups;
    }
    setr(t.c, 2, 0);
    preempt();
    return true;
}

/** Drops the stored wakeups of a thread and returns how many there were. */
bool trap_cancel_wakeup(TrapCall &t) {
    auto it = g_threads.find((int)t.a0);
    uint32_t n = 0;
    if (it != g_threads.end()) {
        n = (uint32_t)it->second->wakeups;
        it->second->wakeups = 0;
    }
    return ret(t, n);
}

/** Ends the wait of a sleeping or semaphore waiting thread with an error result. */
bool trap_release_wait(TrapCall &t) {
    auto it = g_threads.find((int)t.a0);
    if (it != g_threads.end() &&
        (it->second->state == T_SLEEP || it->second->state == T_WAIT_SEMA)) {
        setr(it->second->ctx, 2, kTrapError);
        wake(it->second);
    }
    return ret(t, 0);
}

/** Creates a semaphore from the parameter block of the guest. */
bool trap_create_sema(TrapCall &t) {
    int id = g_next_sema++;
    Sema &s = g_semas[id];
    s.max = (int)guest::rd32(t.a0 + kSemaMaxOffset);
    s.count = (int)guest::rd32(t.a0 + kSemaCountOffset);
    s.attr = guest::rd32(t.a0 + kSemaAttrOffset);
    return ret(t, (uint32_t)id);
}

/** Deletes a semaphore. */
bool trap_delete_sema(TrapCall &t) {
    g_semas.erase((int)t.a0);
    return ret(t, 0);
}

/** Adds one count to a semaphore and wakes the threads that wait. */
bool trap_signal_sema(TrapCall &t) {
    auto it = g_semas.find((int)t.a0);
    if (it == g_semas.end()) {
        return ret(t, kTrapError);
    }
    Sema &s = it->second;
    ++s.count;
    sema_wake_one(s, (int)t.a0);
    setr(t.c, 2, t.a0);
    preempt();
    return true;
}

/** Takes one count of a semaphore without waiting. */
bool trap_poll_sema(TrapCall &t) {
    auto it = g_semas.find((int)t.a0);
    if (it == g_semas.end() || it->second.count <= 0) {
        return ret(t, kTrapError);
    }
    --it->second.count;
    return ret(t, t.a0);
}

/** Takes one count of a semaphore, blocking the running thread when none is free. */
bool trap_wait_sema(TrapCall &t) {
    auto it = g_semas.find((int)t.a0);
    if (it == g_semas.end()) {
        return ret(t, kTrapError);
    }
    Sema &s = it->second;
    if (s.count > 0 && s.waiters.empty()) {
        --s.count;
        return ret(t, t.a0);
    }
    g_cur->state = T_WAIT_SEMA;
    g_cur->wait_sema = (int)t.a0;
    s.waiters.push_back(g_cur->id);
    block_cur();
    return true; // the signaller set the result register
}

/** Fills the status block of a semaphore. */
bool trap_refer_sema_status(TrapCall &t) {
    auto it = g_semas.find((int)t.a0);
    if (it == g_semas.end()) {
        return ret(t, kTrapError);
    }
    if (t.a1) {
        guest::wr32(t.a1, (uint32_t)it->second.count);
        guest::wr32(t.a1 + kSemaStatMaxOffset, (uint32_t)it->second.max);
        guest::wr32(t.a1 + kSemaStatInitOffset, (uint32_t)it->second.count);
        guest::wr32(t.a1 + kSemaStatWaitersOffset, (uint32_t)it->second.waiters.size());
    }
    return ret(t, 0);
}

/** Sets an alarm of a tick count, a handler address and an argument. */
bool trap_set_alarm(TrapCall &t) {
    Alarm al;
    al.id = g_next_alarm++;
    al.ticks = t.a0;
    al.at = k_now_ns() + (uint64_t)t.a0 * kAlarmTickNs;
    al.handler = t.a1;
    al.arg = t.a2;
    g_alarms.push_back(al);
    return ret(t, (uint32_t)al.id);
}

/** Cancels an alarm that has not fired. */
bool trap_release_alarm(TrapCall &t) {
    auto it = std::find_if(g_alarms.begin(), g_alarms.end(),
                           [&](const Alarm &a) { return (uint32_t)a.id == t.a0; });
    if (it == g_alarms.end()) {
        return ret(t, kTrapError);
    }
    g_alarms.erase(it);
    return ret(t, t.a0);
}

/** Registers an interrupt handler for a cause. */
bool trap_add_intc_handler(TrapCall &t) {
    Handler h{g_next_handler++, t.a1, t.a3, gpr(t.c, kRegGp)};
    if (t.a0 < kHandlerSlots) {
        g_intc[t.a0].push_back(h);
    }
    g_handler_cause[h.id] = (int)t.a0;
    return ret(t, (uint32_t)h.id);
}

/** Registers a DMA handler for a channel. */
bool trap_add_dmac_handler(TrapCall &t) {
    Handler h{g_next_handler++, t.a1, t.a3, gpr(t.c, kRegGp)};
    if (t.a0 < kHandlerSlots) {
        g_dmac[t.a0].push_back(h);
    }
    g_handler_cause[h.id] = kDmacCauseBase + (int)t.a0;
    return ret(t, (uint32_t)h.id);
}

/** Removes an interrupt handler by id, and any handler that was left without an address. */
bool trap_remove_intc_handler(TrapCall &t) {
    auto &v = g_intc[t.a0 & kHandlerSlotMask];
    std::erase_if(v, [&](const Handler &h) { return (uint32_t)h.id == t.a1 || !h.fn; });
    return ret(t, 0);
}

/** Removes a DMA handler by id. */
bool trap_remove_dmac_handler(TrapCall &t) {
    auto &v = g_dmac[t.a0 & kHandlerSlotMask];
    std::erase_if(v, [&](const Handler &h) { return (uint32_t)h.id == t.a1; });
    return ret(t, 0);
}

/** Sets or clears one bit of an interrupt mask register. */
void set_mask_bit(uint32_t &mask, uint32_t bit, bool on) {
    const uint32_t flag = 1u << (bit & kBitIndexMask);
    mask = on ? (mask | flag) : (mask & ~flag);
}

/** Enables an interrupt cause. */
bool trap_enable_intc(TrapCall &t) {
    set_mask_bit(g_mask, t.a0, true);
    return ret(t, 1);
}

/** Disables an interrupt cause. */
bool trap_disable_intc(TrapCall &t) {
    set_mask_bit(g_mask, t.a0, false);
    return ret(t, 1);
}

/** Enables a DMA channel. */
bool trap_enable_dmac(TrapCall &t) {
    set_mask_bit(g_dmac_en, t.a0, true);
    return ret(t, 1);
}

/** Disables a DMA channel. */
bool trap_disable_dmac(TrapCall &t) {
    set_mask_bit(g_dmac_en, t.a0, false);
    return ret(t, 1);
}

/** Enables the cause of an interrupt handler and answers success. */
bool trap_enable_intc_handler(TrapCall &t) {
    set_mask_bit(g_mask, t.a0, true);
    return ret(t, 0);
}

/** Enables the channel of a DMA handler and answers success. */
bool trap_enable_dmac_handler(TrapCall &t) {
    set_mask_bit(g_dmac_en, t.a0, true);
    return ret(t, 0);
}

/** Disables the cause of an interrupt handler and answers success. */
bool trap_disable_intc_handler(TrapCall &t) {
    set_mask_bit(g_mask, t.a0, false);
    return ret(t, 0);
}

/** Disables the channel of a DMA handler and answers success. */
bool trap_disable_dmac_handler(TrapCall &t) {
    set_mask_bit(g_dmac_en, t.a0, false);
    return ret(t, 0);
}

/** Builds the table that maps each trap name to the function that serves it. */
std::unordered_map<std::string, TrapFn> make_trap_table() {
    return {
        {"CreateThread", trap_create_thread},
        {"DeleteThread", trap_delete_thread},
        {"StartThread", trap_start_thread},
        {"ExitThread", trap_exit_thread},
        {"ExitDeleteThread", trap_exit_thread},
        {"TerminateThread", trap_terminate_thread},
        {"DisableDispatchThread", trap_ignored},
        {"EnableDispatchThread", trap_ignored},
        {"SuspendThread", trap_ignored},
        {"ResumeThread", trap_ignored},
        {"ChangeThreadPriority", trap_change_priority},
        {"RotateThreadReadyQueue", trap_rotate_ready_queue},
        {"GetThreadId", trap_get_thread_id},
        {"ReferThreadStatus", trap_refer_thread_status},
        {"SleepThread", trap_sleep_thread},
        {"WakeupThread", trap_wakeup_thread},
        {"CancelWakeupThread", trap_cancel_wakeup},
        {"ReleaseWaitThread", trap_release_wait},
        {"CreateSema", trap_create_sema},
        {"DeleteSema", trap_delete_sema},
        {"SignalSema", trap_signal_sema},
        {"PollSema", trap_poll_sema},
        {"WaitSema", trap_wait_sema},
        {"ReferSemaStatus", trap_refer_sema_status},
        {"SetAlarm", trap_set_alarm},
        {"ReleaseAlarm", trap_release_alarm},
        {"AddIntcHandler", trap_add_intc_handler},
        {"AddIntcHandler2", trap_add_intc_handler},
        {"AddDmacHandler", trap_add_dmac_handler},
        {"AddDmacHandler2", trap_add_dmac_handler},
        {"RemoveIntcHandler", trap_remove_intc_handler},
        {"RemoveDmacHandler", trap_remove_dmac_handler},
        {"EnableIntc", trap_enable_intc},
        {"DisableIntc", trap_disable_intc},
        {"EnableDmac", trap_enable_dmac},
        {"DisableDmac", trap_disable_dmac},
        {"EnableIntcHandler", trap_enable_intc_handler},
        {"EnableDmacHandler", trap_enable_dmac_handler},
        {"DisableIntcHandler", trap_disable_intc_handler},
        {"DisableDmacHandler", trap_disable_dmac_handler},
    };
}

} // namespace

/** Serves a kernel trap by name. Returns false for a name that the kernel does not know. */
bool k_syscall(const std::string &raw, R5900Context *c) {
    static const std::unordered_map<std::string, TrapFn> table = make_trap_table();
    if (!g_main.ctx) {
        g_main.ctx = c;
    }
    auto it = table.find(base_name(raw));
    if (it == table.end()) {
        return false;
    }
    TrapCall call{c, gpr(c, kRegA0), gpr(c, kRegA1), gpr(c, kRegA2), gpr(c, kRegA3)};
    return it->second(call);
}
