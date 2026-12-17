// SPDX-License-Identifier: GPL-3.0-or-later
// Frame timing shared by the guest clock, the display cap and the tests. Nothing here touches a device.
#pragma once
#include <cstdint>
#include <cstdio>
#include <vector>

namespace dfs::sys {

// Frame time percentiles and spikes over a run of frame durations in nanoseconds.
struct FrameStats {
    uint64_t p50 = 0, p95 = 0, p99 = 0, max = 0, spikes = 0;
    double jitter_ns = 0;  // standard deviation of the frame time
};
// A spike is a frame longer than spike_factor times the median.
FrameStats frame_stats(std::vector<uint64_t> frame_ns, double spike_factor = 2.0);

// The fixed rate clock of the simulation. It fires on a wall clock cadence whatever the display does, so the
// time one frame takes to draw or present never changes how fast the game runs.
class VblankClock {
public:
    VblankClock(uint64_t period_ns, uint32_t max_catch_up) : period_(period_ns), max_catch_up_(max_catch_up) {}
    void set_period(uint64_t period_ns) { if (period_ns) period_ = period_ns; }
    uint64_t period() const { return period_; }
    // Whole vblanks owed at now_ns, at most max_catch_up. A longer stall drops the surplus instead of racing.
    uint32_t due(uint64_t now_ns);
    uint64_t next() const { return next_; }
    // Moves the schedule by time the guest was not running, such as a pause.
    void skip(uint64_t ns) { if (next_) next_ += ns; }
    void restart() { next_ = 0; }

private:
    uint64_t period_;
    uint32_t max_catch_up_;
    uint64_t next_ = 0;
};

// Records frame to frame intervals and the cost of the work done at each frame.
class FrameProfile {
public:
    void frame(uint64_t now_ns, uint64_t work_ns);
    FrameStats intervals() const { return frame_stats(intervals_); }
    FrameStats work() const { return frame_stats(work_); }
    size_t frames() const { return work_.size(); }
    void report(std::FILE *out, const char *label) const;

private:
    std::vector<uint64_t> intervals_, work_;
    uint64_t last_ = 0;
};
}  // namespace dfs::sys
