// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_threads.h"
#include "sys_benchmark.h"
#include "sys_report.h"
#include "sys_time.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <ctime>
#include <pthread.h>
#include <unistd.h>
#endif

namespace dfs::sys {
namespace {
/** What the system name of every thread of the game starts with. */
constexpr const char *kNamePrefix = "df2k-";

#ifdef _WIN32
/** What reads the processor time of one thread from any other. */
using ThreadClock = HANDLE;

/** Adds the kernel and the user time of a thread or process, which Windows counts in 100 ns. */
uint64_t windows_time(const FILETIME &kernel, const FILETIME &user) {
    constexpr uint64_t kNsPerFileTime = 100;
    constexpr unsigned kHighBits = 32;
    const auto ticks = [](const FILETIME &t) {
        return uint64_t(t.dwHighDateTime) << kHighBits | t.dwLowDateTime;
    };
    return (ticks(kernel) + ticks(user)) * kNsPerFileTime;
}

/** Opens the clock of the calling thread. */
ThreadClock own_clock() {
    HANDLE thread = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread, 0,
                         FALSE, DUPLICATE_SAME_ACCESS)) {
        throw std::runtime_error("Cannot open the clock of a thread");
    }
    return thread;
}

/** Closes the clock of a thread that ends. */
void close_clock(ThreadClock clock) {
    CloseHandle(clock);
}

/** Reads the clock of a live thread. */
uint64_t read_clock(ThreadClock clock) noexcept {
    FILETIME created, ended, kernel, user;
    return GetThreadTimes(clock, &created, &ended, &kernel, &user) ? windows_time(kernel, user) : 0;
}

/** Shows the role as the description of the thread. A Windows before 10 1607 has no such call and
 *  keeps the role in the report only. */
void show_name(const char *role) {
    using Describe = HRESULT(WINAPI *)(HANDLE, PCWSTR);
    const FARPROC found = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription");
    if (!found) {
        return;
    }
    const std::string name = std::string(kNamePrefix) + role;
    const std::wstring wide(name.begin(), name.end());
    const auto describe = reinterpret_cast<Describe>(reinterpret_cast<void *>(found));
    if (FAILED(describe(GetCurrentThread(), wide.c_str()))) {
        throw std::runtime_error("Cannot name the thread " + name);
    }
}
#else
/** What reads the processor time of one thread from any other. */
using ThreadClock = clockid_t;

/** Opens the clock of the calling thread. */
ThreadClock own_clock() {
    ThreadClock clock{};
    if (pthread_getcpuclockid(pthread_self(), &clock) != 0) {
        throw std::runtime_error("Cannot open the clock of a thread");
    }
    return clock;
}

/** A thread clock of POSIX holds nothing. */
void close_clock(ThreadClock) {}

/** Reads a processor clock. The clock of a live thread always reads, so a failure ends the program,
 *  also while a thread ends, where nothing may be thrown. */
uint64_t read_clock(ThreadClock clock) noexcept {
    timespec at{};
    if (clock_gettime(clock, &at) != 0) {
        std::perror("Cannot read the clock of a thread");
        std::abort();
    }
    return uint64_t(at.tv_sec) * kNsPerSecond + uint64_t(at.tv_nsec);
}

/** Shows the role as the name of the thread, except on the first thread of the process. */
void show_name(const char *role) {
#ifdef __linux__
    if (gettid() == getpid()) {
        return;
    }
    const std::string name = std::string(kNamePrefix) + role;
    if (pthread_setname_np(pthread_self(), name.c_str()) != 0) {
        throw std::invalid_argument("Not a thread name: " + name);
    }
#else
    (void)role;
#endif
}
#endif

/** The live threads with a role, and the time of the ones that ended. */
template <class Row> struct Roles {
    std::mutex lock;
    std::vector<const Row *> live;
    std::map<std::string, uint64_t> ended;
};

/** The one table of a row type. It is never destroyed, since a thread may end after the statics. */
template <class Row> Roles<Row> &roles() {
    static auto *const table = new Roles<Row>();
    return *table;
}
} // namespace

/** One live thread. */
struct ThreadRole::Row {
    std::string role;
    ThreadClock clock;
    /** The time of the ended threads of its role, which exists from the start of the thread so that
     *  its end allocates nothing. */
    uint64_t *ended = nullptr;
};

/** Names the thread and enters it into the table. */
ThreadRole::ThreadRole(const char *role) : row_(std::make_unique<Row>(Row{role, own_clock()})) {
    show_name(role);
    auto &table = roles<Row>();
    const std::lock_guard guard(table.lock);
    row_->ended = &table.ended.try_emplace(row_->role, 0).first->second;
    table.live.push_back(row_.get());
}

/** Books the time of the thread and takes it out of the table. */
ThreadRole::~ThreadRole() {
    auto &table = roles<Row>();
    const std::lock_guard guard(table.lock);
    *row_->ended += read_clock(row_->clock);
    std::erase(table.live, row_.get());
    close_clock(row_->clock);
}

std::vector<ThreadTime> thread_times() {
    auto &table = roles<ThreadRole::Row>();
    const std::lock_guard guard(table.lock);
    auto total = table.ended;
    for (const ThreadRole::Row *row : table.live) {
        total[row->role] += read_clock(row->clock);
    }
    std::vector<ThreadTime> times;
    for (const auto &[role, ns] : total) {
        times.push_back({role, ns});
    }
    return times;
}

void write_thread_times(std::FILE *out, uint64_t fields) {
    if (fields == 0) {
        return;
    }
    const auto per_field = [fields](uint64_t ns) {
        return double(ns) / double(kNsPerMillisecond) / double(fields);
    };
    // The process is read last, so its time is never below the sum of the roles.
    const std::vector<ThreadTime> times = thread_times();
    uint64_t other = process_cpu_ns();
    dfs_write_text(out, "telemetry: thread cpu ms per field");
    for (const ThreadTime &time : times) {
        dfs_write_text(out, " %s=%.3f", time.role.c_str(), per_field(time.cpu_ns));
        other -= std::min(other, time.cpu_ns);
    }
    dfs_write_text(out, " other=%.3f\n", per_field(other));
}
} // namespace dfs::sys
