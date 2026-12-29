// SPDX-License-Identifier: GPL-3.0-or-later
// The real raster thread, clock and timed wait of the GS queue.
#include "gs/gs_queue_host.h"
#include "sys/sys_threads.h"
#include <chrono>
#include <thread>

namespace dfs::gs::host {
namespace {
// How long a waiting producer sleeps before it runs the GPU wait hook again.
constexpr auto kHookPoll = std::chrono::milliseconds(1);
std::thread *g_raster = nullptr;
} // namespace

uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

void start_raster(void (*body)()) {
    g_raster = new std::thread([body] {
        const sys::ThreadRole role(sys::kRasterRole);
        body();
    });
}

void join_raster() {
    g_raster->join();
    delete g_raster;
    g_raster = nullptr;
}

bool wait_producer(std::condition_variable &wake, std::unique_lock<std::mutex> &guard,
                   const std::function<bool()> &done) {
    return wake.wait_for(guard, kHookPoll, done);
}
} // namespace dfs::gs::host
