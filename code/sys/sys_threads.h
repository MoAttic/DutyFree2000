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
/** The roles of the threads the game starts. The system names such a thread "df2k-" and its role,
 *  so a role has at most 10 characters: a Linux thread name holds 15. */
inline constexpr const char *kMainRole = "main";
inline constexpr const char *kRasterRole = "raster";
inline constexpr const char *kPresentRole = "present";
inline constexpr const char *kAudioRole = "audio";
inline constexpr const char *kMusicRole = "music";
inline constexpr const char *kPixelRole = "pixels";

/** Gives the calling thread a role for as long as it lives. It must end on the thread that made it.
 *  On Linux the first thread of the process keeps its name, since the system shows that one as
 *  the name of the program. A thread that a library starts from a named thread carries that name
 *  until the library names it. */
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
/** Writes one line with the processor time of each role per field, and of the threads without a
 *  role, which a library started, such as the physics. It writes nothing before the first field. */
void write_thread_times(std::FILE *out, uint64_t fields);
} // namespace dfs::sys
