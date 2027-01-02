// SPDX-License-Identifier: GPL-3.0-or-later
// The processor time by role: a role counts while its thread lives, stays after it ended, and is
// summed over the threads that shared it.
#include "dfs_check.h"
#include "fakes/captured_log.h"
#include "sys/sys_benchmark.h"
#include "sys/sys_threads.h"
#include <algorithm>
#ifdef __linux__
#include <pthread.h>
#endif
#include <string>
#include <thread>

namespace {
/** The time of a role, zero for one that never was. */
uint64_t time_of(const std::string &role) {
    const auto times = dfs::sys::thread_times();
    const auto found = std::ranges::find(times, role, &dfs::sys::ThreadTime::role);
    return found == times.end() ? 0 : found->cpu_ns;
}

/** Keeps the processor busy until the role has grown past a time. */
void work_past(const std::string &role, uint64_t ns) {
    while (time_of(role) <= ns) {
    }
}

void an_ended_thread_keeps_its_time() {
    uint64_t seen = 0;
    std::thread([&] {
        const dfs::sys::ThreadRole role("first");
        work_past("first", 0);
        seen = time_of("first");
    }).join();
    CHECK(seen > 0 && time_of("first") >= seen);
}

void threads_of_a_role_add_up() {
    const uint64_t before = time_of("first");
    std::thread([before] {
        const dfs::sys::ThreadRole role("first");
        work_past("first", before);
    }).join();
    CHECK(time_of("first") > before);
}

#ifdef __linux__
/** A profiler of the host tells the threads of the game apart by these names. */
void the_system_names_a_thread_by_its_role() {
    std::string name;
    std::thread([&] {
        const dfs::sys::ThreadRole role(dfs::sys::kPresentRole);
        char text[16] = {};
        CHECK(pthread_getname_np(pthread_self(), text, sizeof text) == 0);
        name = text;
    }).join();
    CHECK(name == "df2k-present");
}
#endif

void the_report_names_every_role() {
    CHECK(dfs::test::logged([] { dfs::sys::write_thread_times(stderr, 0); }).empty());
    const std::string text = dfs::test::logged([] { dfs::sys::write_thread_times(stderr, 2); });
    CHECK(text.starts_with("telemetry: thread cpu ms per field first="));
    CHECK(text.find(" other=") != std::string::npos && text.ends_with("\n"));
}
} // namespace

int main() {
    test_begin();
    CHECK(time_of("first") == 0);
    an_ended_thread_keeps_its_time();
    threads_of_a_role_add_up();
#ifdef __linux__
    the_system_names_a_thread_by_its_role();
#endif
    the_report_names_every_role();
    CHECK(dfs::sys::process_cpu_ns() >= time_of("first"));
    return test_finish();
}
