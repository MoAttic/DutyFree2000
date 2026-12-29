// SPDX-License-Identifier: GPL-3.0-or-later
/** The long lived threads of the game by role, and the processor time each has used. A debugger and
 *  the telemetry report name them by it. */
#pragma once
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace dfs::sys {
/** The roles of the threads the game starts. A role is shorter than 16 characters, the most a
 *  Linux thread name holds. */
inline constexpr const char *kGuestRole = "guest";
inline constexpr const char *kRasterRole = "raster";
inline constexpr const char *kPresenterRole = "presenter";
inline constexpr const char *kAudioRole = "audio";
inline constexpr const char *kMusicRole = "music";

/** Gives the calling thread a role for as long as it lives. It must end on the thread that made it.
 *  The first thread of the process keeps its name, since the system shows that one as the name of
 *  the program. */
class ThreadRole {
  public:
    explicit ThreadRole(const char *role);
    ThreadRole(const ThreadRole &) = delete;
    ThreadRole &operator=(const ThreadRole &) = delete;
    ~ThreadRole();

  private:
    struct Row;
    std::unique_ptr<Row> row_;
    friend std::vector<struct ThreadTime> thread_times();
};

/** The processor time of all threads that have or had one role. */
struct ThreadTime {
    std::string role;
    uint64_t cpu_ns = 0;
};
/** Reads the processor time of every role so far, in the order of their names. Any thread. */
std::vector<ThreadTime> thread_times();
/** Reads the processor time of the whole process. What no role accounts for is the work of threads
 *  that a library started, such as the physics. */
uint64_t process_cpu_ns();
/** Writes one line with the processor time of each role per field, and of the threads without a
 *  role. It writes nothing before the first field. */
void write_thread_times(std::FILE *out, uint64_t fields);
} // namespace dfs::sys
