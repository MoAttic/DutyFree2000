// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#include <exception>
#include <pthread.h>
#include <shimmy/runtime/clock.h>
#include <shimmy/runtime/cpu_budget.h>
#include <system_error>

namespace dfs::sys {
uint64_t monotonic_ns() {
    return shimmy_clock_now();
}

int apply_low_end_env_hints() {
    return shimmy_runtime_apply_low_end_env_hints(nullptr);
}

int run(size_t stack_bytes, const std::function<int()> &entry) {
    struct Job {
        const std::function<int()> &entry;
        int result;
        std::exception_ptr error;
    } job{entry, 1, {}};
    auto start = [](void *arg) -> void * {
        auto &job = *static_cast<Job *>(arg);
        try {
            job.result = job.entry();
        } catch (...) {
            job.error = std::current_exception();
        }
        return nullptr;
    };

    pthread_attr_t attr;
    int err = pthread_attr_init(&attr);
    if (err)
        throw std::system_error(err, std::generic_category(), "pthread_attr_init");
    pthread_t thread;
    err = pthread_attr_setstacksize(&attr, stack_bytes);
    if (!err)
        err = pthread_create(&thread, &attr, start, &job);
    pthread_attr_destroy(&attr);
    if (err)
        throw std::system_error(err, std::generic_category(), "start guest thread");
    if (pthread_join(thread, nullptr))
        std::terminate(); // The thread borrows job.
    if (job.error)
        std::rethrow_exception(job.error);
    return job.result;
}
} // namespace dfs::sys
