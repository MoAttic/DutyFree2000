// SPDX-License-Identifier: GPL-3.0-or-later
// The host seam of the GS raster queue: the raster thread, the clock and the timed wait of the
// producer. gs_queue_host.cpp holds the real ones. The queue test links fakes in their place, so it
// runs the raster on its own thread and never waits on a clock.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>

namespace dfs::gs {
/** Raster side. Runs every pending item in order, and returns false when none was pending. */
bool run_pending();
} // namespace dfs::gs

namespace dfs::gs::host {
/** Reads the steady clock in nanoseconds. */
uint64_t now_ns();
/** Starts the raster thread on body. */
void start_raster(void (*body)());
/** Joins the raster thread once its body returned. */
void join_raster();
/** Waits at most one short step for done under guard, and returns what done says then. */
bool wait_producer(std::condition_variable &wake, std::unique_lock<std::mutex> &guard,
                   const std::function<bool()> &done);
} // namespace dfs::gs::host
