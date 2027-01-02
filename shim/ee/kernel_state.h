// SPDX-License-Identifier: GPL-3.0-or-later
// The state the two kernel files share: threads, semaphores, alarms, interrupt handlers and the
// scheduler calls that move between them. kernel.cpp owns the scheduler and the clock. The traps
// of kernel_trap.cpp read and change this state through the names below.
#pragma once
#include "fiber_watch.h"
#include "shim.h"
#include <cstdint>
#include <deque>
#include <exception>
#include <map>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#elif defined(__ANDROID__)
#include <semaphore>
#include <thread>
#else
#include <sys/mman.h>
#include <ucontext.h>
#endif

namespace kern {

/** Mask that folds a guest address into the physical window of the console. */
inline constexpr uint32_t kPhysicalMask = 0x1FFFFFFFu;
/** Mask that aligns a guest stack pointer down to sixteen bytes. */
inline constexpr uint32_t kStackAlignBytes = 16;
inline constexpr uint32_t kStackAlignMask = ~(kStackAlignBytes - 1);
/** Shift that turns mebibytes into bytes, then the size of the host stack in those units. */
inline constexpr unsigned kMebibyteShift = 20;
/** Bytes of the host stack that every guest thread runs on. */
inline constexpr size_t kBytesPerMebibyte = size_t{1} << kMebibyteShift;
inline constexpr size_t kHostStackMebibytes = 8;
inline constexpr size_t kHostStackBytes = kHostStackMebibytes * kBytesPerMebibyte;
/** Bytes of the host stack of the entry thread, which runs the start of the program. */
inline constexpr size_t kEntryStackMebibytes = 64;
inline constexpr size_t kEntryStackBytes = kEntryStackMebibytes * kBytesPerMebibyte;
/** Bits in the half of a thread pointer that is passed to a thread entry. */
inline constexpr unsigned kHalfPointerBits = 32;
/** Packs a pointer into 64 bits, which hold it on 32 bit and on 64 bit hosts alike. */
inline uint64_t pointer_token(const void *p) {
    return reinterpret_cast<uintptr_t>(p);
}
/** Unpacks the pointer that pointer_token packed from the two halves makecontext passes. */
inline void *pointer_from_halves(unsigned lo, unsigned hi) {
    const uint64_t token = (static_cast<uint64_t>(hi) << kHalfPointerBits) | lo;
    return reinterpret_cast<void *>(static_cast<uintptr_t>(token));
}
/** How long one alarm tick lasts in nanoseconds, one horizontal line of the video signal. */
inline constexpr uint64_t kAlarmTickNs = 63552;
/** Count of interrupt cause and DMA channel slots. */
inline constexpr uint32_t kHandlerSlots = 16;
/** Mask that folds a cause number into the handler slots. */
inline constexpr uint32_t kHandlerSlotMask = kHandlerSlots - 1;
/** Mask that folds a bit number into one 32 bit mask register. */
inline constexpr uint32_t kBitIndexMask = 31;

/** Index of the first argument register of the guest calling convention. */
inline constexpr int kRegA0 = 4;
/** Index of the second argument register. */
inline constexpr int kRegA1 = 5;
/** Index of the third argument register. */
inline constexpr int kRegA2 = 6;
/** Index of the fourth argument register. */
inline constexpr int kRegA3 = 7;
/** Index of the global pointer register. */
inline constexpr int kRegGp = 28;
/** Index of the stack pointer register. */
inline constexpr int kRegSp = 29;
/** Index of the return address register. */
inline constexpr int kRegRa = 31;

/** Scheduling state of a guest thread. */
enum ThreadState { T_DORMANT, T_READY, T_RUN, T_WAIT_SEMA, T_SLEEP, T_SUSPEND };

/** How a thread goes on when it next gets the cpu. A load rebuilds the host side of every thread
 *  and starts it at its saved program counter, the one that stood at the field boundary inside
 *  the delivery it had begun. */
enum class Resume : uint8_t { InPlace, AtPc, AtBoundary };

/** One guest thread with the host context that runs it. */
struct Thread {
    int id = 0, state = T_DORMANT, prio = 0, wakeups = 0, wait_sema = 0;
    bool suspended = false;
    uint32_t entry = 0, stack = 0, stack_size = 0, gp = 0, attr = 0, arg = 0;
    int64_t seq = 0;
    R5900Context *ctx = nullptr;
    /** The registers of the innermost host call into guest code. A native routine may run guest
     * code on a copy of the registers, and then the stack pointer of ctx is not the one in use.
     * Null while no host call stands on the thread. */
    R5900Context *inner = nullptr;
    /** The registers that the guest code of the thread runs on now. */
    R5900Context *live() const {
        return inner ? inner : ctx;
    }
    /** Host frames below the running guest code that a saved state could not name. */
    int nested = 0;
    Resume resume_from = Resume::InPlace;
#if defined(_WIN32)
    void *fiber = nullptr;
#elif defined(__ANDROID__)
    // Bionic has no swapcontext. Only the thread holding the scheduler token runs.
    std::binary_semaphore resume{0};
    std::thread worker;
    bool stop = false;
    /** The exception that unwinds a worker thread that the scheduler retires. */
    struct Stopped {};
    /** Parks the calling worker until the scheduler hands it the token. */
    void wait() {
        resume.acquire();
        if (stop)
            throw Stopped{};
    }
    /** Stops and joins the worker thread of this guest thread. */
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
    FiberWatch watch;
#endif
    ~Thread();
};

/** One counting semaphore with the ids of the threads that wait on it. */
struct Sema {
    int count = 0, max = 0;
    std::deque<int> waiters;
    uint32_t attr = 0;
};

/** One alarm that calls a guest handler once its time comes. */
struct Alarm {
    int id;
    uint64_t at;
    uint32_t handler, arg, ticks;
};

/** One interrupt or DMA handler registered by the guest. */
struct Handler {
    int id;
    uint32_t fn, arg, gp;
};

extern std::map<int, Thread *> g_threads;
extern std::map<int, Sema> g_semas;
extern std::vector<Alarm> g_alarms;
extern std::vector<Handler> g_intc[kHandlerSlots], g_dmac[kHandlerSlots];
extern std::map<int, int> g_handler_cause;
extern Thread *g_cur;
extern Thread g_main;
/** The host side that steps the guest. It is no guest thread and is in no table. */
extern Thread g_host;
/** The exception that ended a guest thread, which the host side throws again. */
extern std::exception_ptr worker_error;
extern int g_next_thread, g_next_sema, g_next_alarm, g_next_handler;
extern int64_t g_seq;
extern uint32_t g_mask, g_dmac_en;

/** Reads the low word of a general register of a guest context. */
uint32_t gpr(R5900Context *c, int r);
/** Writes a sign extended word into a general register of a guest context. */
void setr(R5900Context *c, int r, uint32_t v);
/** Picks the ready thread of the best priority, counting the running one when asked. */
Thread *best_ready(bool include_cur);
/** Gives the cpu to a thread and returns when the caller is scheduled again. */
void switch_to(Thread *t);
/** Gives the cpu to a better ready thread when one exists. */
void preempt();
/** Runs other threads and the clock until the current thread is ready again. */
void block_cur();
/** Marks a thread ready and queues it behind the others of its priority. */
void wake(Thread *t);
/** Frees the host context that a finished run of the thread left behind. */
void release_host_context(Thread *t);
/** Makes the host fiber, worker or context that runs the thread. False when the host refuses. */
bool create_host_context(Thread *t);
/** Runs a guest thread entry on its host stack. The pointer arrives in two halves. */
void thread_main(unsigned lo, unsigned hi);

} // namespace kern
