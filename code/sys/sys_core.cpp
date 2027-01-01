// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include <cmath>
#include <exception>
#include <pthread.h>
extern "C" {
#include <shimmy/runtime/clock.h>
#include <shimmy/runtime/cpu_budget.h>
}
#include <system_error>

namespace dfs::sys {
namespace {
/** The work handed to the guest thread and what it brings back. */
struct Job {
    const std::function<int()> &entry;
    int result;
    std::exception_ptr error;
};

/** Runs the job entry on the new thread and keeps any exception for the caller to rethrow. */
void *run_job(void *arg) {
    auto &job = *static_cast<Job *>(arg);
    try {
        job.result = job.entry();
    } catch (...) {
        job.error = std::current_exception();
    }
    return nullptr;
}

/** Starts a thread with the stack size on the job, failing fast with the system error. */
pthread_t start_thread(size_t stack_bytes, Job &job) {
    pthread_attr_t attr;
    int err = pthread_attr_init(&attr);
    if (err) {
        throw std::system_error(err, std::generic_category(), "pthread_attr_init");
    }
    pthread_t thread;
    err = pthread_attr_setstacksize(&attr, stack_bytes);
    if (!err) {
        err = pthread_create(&thread, &attr, run_job, &job);
    }
    pthread_attr_destroy(&attr);
    if (err) {
        throw std::system_error(err, std::generic_category(), "start guest thread");
    }
    return thread;
}
} // namespace

/** Reads the shimmy clock, which answers in seconds. */
uint64_t monotonic_ns() {
    constexpr double kNsPerSecond = 1e9;
    return static_cast<uint64_t>(std::llround(shimmy_clock_now(nullptr) * kNsPerSecond));
}

/** Asks the processor itself, so this file is built without any of those instructions. */
bool processor_ready() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("sse4.2") != 0 && __builtin_cpu_supports("popcnt") != 0;
#else
    return true;
#endif
}

/** Lets shimmy apply its hints for slow devices. */
int apply_low_end_env_hints() {
    return shimmy_runtime_apply_low_end_env_hints(nullptr);
}

/** Runs entry on a big stack thread and waits for it, rethrowing what it threw. */
int run(size_t stack_bytes, const std::function<int()> &entry) {
    // SDL sets its clock up at the first read without a lock, so that is over before any thread
    // runs.
    (void)monotonic_ns();
    Job job{entry, 1, {}};
    const pthread_t thread = start_thread(stack_bytes, job);
    if (pthread_join(thread, nullptr)) {
        std::terminate(); // The thread borrows job.
    }
    if (job.error) {
        std::rethrow_exception(job.error);
    }
    return job.result;
}
} // namespace dfs::sys
