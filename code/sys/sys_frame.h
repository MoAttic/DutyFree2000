// SPDX-License-Identifier: GPL-3.0-or-later
// Frame timing shared by the guest clock, the display cap and the tests. Nothing here touches a
// device.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "sys_time.h"

namespace dfs::sys {

// Frame time percentiles and spikes over a run of frame durations in nanoseconds.
struct FrameStats {
    uint64_t p50 = 0, p95 = 0, p99 = 0, max = 0, spikes = 0;
    double jitter_ns = 0; // standard deviation of the frame time
};
// A spike is a frame longer than spike_factor times the median.
FrameStats frame_stats(std::vector<uint64_t> frame_ns, double spike_factor = 2.0);

// The fixed rate clock of the simulation, a TickClock from sys_time. It fires on a wall clock
// cadence whatever the display does, so the time one frame takes to draw or present never changes
// how fast the game runs. A stall past max_catch_up drops wall time, never a tick.
class VblankClock {
  public:
    VblankClock(uint64_t period_ns, uint32_t max_catch_up)
        : period_(period_ns), clock_(tick_rate_for_period(period_ns), max_catch_up) {}
    void set_period(uint64_t period_ns) {
        if (period_ns) {
            period_ = period_ns;
            clock_.set_rate(tick_rate_for_period(period_ns));
        }
    }
    uint64_t period() const {
        return period_;
    }
    // Whole vblanks owed at now_ns, at most max_catch_up.
    uint32_t due(uint64_t now_ns) {
        return clock_.advance(now_ns);
    }
    uint64_t next() const {
        return clock_.next_ns();
    }
    TickAlpha alpha(uint64_t now_ns) const {
        return clock_.alpha(now_ns);
    }
    // Moves the schedule by time the guest was not running, such as a pause.
    void skip(uint64_t ns) {
        clock_.skip(ns);
    }
    void restart() {
        clock_.restart();
    }

  private:
    uint64_t period_;
    TickClock clock_;
};

// Records frame to frame intervals and the cost of the work done at each frame.
class FrameProfile {
  public:
    void frame(uint64_t now_ns, uint64_t work_ns);
    FrameStats intervals() const {
        return frame_stats(intervals_);
    }
    FrameStats work() const {
        return frame_stats(work_);
    }
    size_t frames() const {
        return work_.size();
    }
    void report(std::FILE *out, const char *label) const;

  private:
    std::vector<uint64_t> intervals_, work_;
    uint64_t last_ = 0;
};

// Host time spent inside one presented field, split by who spent it. The kernel fills one per field
// it shows. The guest share is what is left of the interval once the measured parts are taken out.
struct FieldCost {
    uint64_t at_ns = 0;      // when the field boundary was reached
    uint64_t gs_ns = 0;      // GS packet decode and software rasterizing since the last field
    uint64_t present_ns = 0; // display readout, conversion and the host present
    uint64_t audio_ns = 0;   // mixing the field's audio
    uint64_t idle_ns = 0;    // sleeping while every guest thread waited
    uint32_t owed = 1; // fields the clock owed at this boundary, above one is a catch up burst
    uint64_t readout_ns =
        0; // the part of present_ns that read and deinterlaced the frame out of GS memory
    // One time host work the guest clock was told to skip, such as opening the window. It is
    // removed from the interval and from present_ns, so it is neither a hitch nor a present cost.
    uint64_t excluded_ns = 0;
};

// Running totals the GS, the scheduler and the field boundary add to while a telemetry run is on.
// The kernel takes and clears them at each field boundary. Only the running guest thread writes
// them.
struct TelemetryCounters {
    bool on = false;
    uint64_t gs_ns = 0, present_ns = 0, audio_ns = 0, idle_ns = 0, readout_ns = 0, excluded_ns = 0;
    FieldCost take(uint64_t at_ns, uint32_t owed) {
        const FieldCost cost{at_ns,   gs_ns, present_ns, audio_ns,
                             idle_ns, owed,  readout_ns, excluded_ns};
        gs_ns = present_ns = audio_ns = idle_ns = readout_ns = excluded_ns = 0;
        return cost;
    }
};
TelemetryCounters &telemetry_counters();

// Worst frame CPU and render time of a run, kept apart for the startup window and the steady state
// after it. CPU is the guest program plus the audio mix. Render is GS rasterizing plus the display
// readout and present.
class FrameTelemetry {
  public:
    explicit FrameTelemetry(uint64_t period_ns, size_t startup_fields = 600)
        : period_(period_ns), startup_fields_(startup_fields) {}
    void set_period(uint64_t period_ns) {
        if (period_ns)
            period_ = period_ns;
    }
    // Takes the costs spent since the previous boundary. The first call only anchors the clock.
    void field(const FieldCost &cost);
    struct Window {
        size_t fields = 0;
        FrameStats interval, cpu, render;
        FrameStats gs, readout, host; // render split: rasterizing, GS memory readout, host present
        uint64_t hitches = 0;         // intervals longer than one and a half field periods
        uint64_t bursts = 0;          // boundaries that owed more than one field
    };
    Window startup() const {
        return window(0, std::min(samples_.size(), startup_fields_));
    }
    Window steady() const {
        return window(std::min(samples_.size(), startup_fields_), samples_.size());
    }
    size_t fields() const {
        return samples_.size();
    }
    // One line per window: "telemetry: window=startup fields=N worst_cpu_ms=... ".
    void report(std::FILE *out) const;

  private:
    struct Sample {
        uint64_t interval, cpu, render, gs, readout, host;
        uint32_t owed;
    };
    Window window(size_t first, size_t last) const;
    uint64_t period_;
    size_t startup_fields_;
    uint64_t last_at_ = 0;
    std::vector<Sample> samples_;
};
} // namespace dfs::sys
