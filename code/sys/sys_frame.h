// SPDX-License-Identifier: GPL-3.0-or-later
/** Frame timing shared by the guest clock, the display cap and the tests. Nothing here touches a
 *  device. */
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <vector>

#include "sys_time.h"

namespace dfs::sys {

/** The share of a sorted run the 50th, 95th and 99th percentile sit at. */
inline constexpr double kPercentile50 = 0.50;
inline constexpr double kPercentile95 = 0.95;
inline constexpr double kPercentile99 = 0.99;
/** A spike is a frame longer than this many times the median. */
inline constexpr double kSpikeFactor = 2.0;

/** Frame time percentiles and spikes over a run of frame durations in nanoseconds. */
struct FrameStats {
    uint64_t p50 = 0, p95 = 0, p99 = 0, max = 0, spikes = 0;
    double jitter_ns = 0; // standard deviation of the frame time
};
/** Summarizes frame durations, counting a spike when a frame is longer than spike_factor times the
 *  median. */
FrameStats frame_stats(std::vector<uint64_t> frame_ns, double spike_factor = kSpikeFactor);

/** The fixed rate clock of the simulation, a TickClock from sys_time. It fires on a wall clock
 *  cadence whatever the display does, so the time one frame takes to draw or present never changes
 *  how fast the game runs. A stall past max_catch_up drops wall time, never a tick. */
class VblankClock {
  public:
    /** Starts a clock of one field period that owes at most max_catch_up fields at once. */
    VblankClock(uint64_t period_ns, uint32_t max_catch_up) noexcept
        : period_(period_ns), clock_(tick_rate_for_period(period_ns), max_catch_up) {}
    /** Changes the field period, ignoring zero. */
    void set_period(uint64_t period_ns) {
        if (period_ns) {
            period_ = period_ns;
            clock_.set_rate(tick_rate_for_period(period_ns));
        }
    }
    /** Reads the field period in nanoseconds. */
    uint64_t period() const {
        return period_;
    }
    /** Counts the whole vblanks owed at now_ns, at most max_catch_up. */
    uint32_t due(uint64_t now_ns) {
        return clock_.advance(now_ns);
    }
    /** Gives the wall time of the next vblank, zero before the first call to due. */
    uint64_t next() const {
        return clock_.next_ns();
    }
    /** Tells where now_ns sits inside the current field. */
    TickAlpha alpha(uint64_t now_ns) const {
        return clock_.alpha(now_ns);
    }
    /** Moves the schedule by time the guest was not running, such as a pause. */
    void skip(uint64_t ns) {
        clock_.skip(ns);
    }
    /** Forgets the anchor so the next call to due starts a new grid. */
    void restart() {
        clock_.restart();
    }

  private:
    uint64_t period_;
    TickClock clock_;
};

/** Records frame to frame intervals and the cost of the work done at each frame. */
class FrameProfile {
  public:
    /** Records a frame that ended at now_ns after work_ns of work. */
    void frame(uint64_t now_ns, uint64_t work_ns);
    /** Summarizes the frame to frame intervals. */
    FrameStats intervals() const {
        return frame_stats(intervals_);
    }
    /** Summarizes the work per frame. */
    FrameStats work() const {
        return frame_stats(work_);
    }
    /** Counts the frames recorded. */
    size_t frames() const {
        return work_.size();
    }
    /** Writes one summary line under a label. */
    void report(std::FILE *out, const char *label) const;

  private:
    std::vector<uint64_t> intervals_, work_;
    uint64_t last_ = 0;
};

/** An interval between two shown frames past this is a spike. */
inline constexpr uint64_t kSpikeIntervalNs = 25'000'000;
/** The frames the timing ring keeps. */
inline constexpr size_t kFrameRingSize = 512;

/** When the host last emptied its input event queue, zero before the first time. The presenter
 *  reads it as a frame is handed over, so a report tells how old the newest input poll was. */
inline std::atomic<uint64_t> g_input_polled_ns{0};

/** One shown frame. The ring fills the interval from the time of the frame before. */
struct FrameRecord {
    uint64_t at_ns = 0;               /**< When the frame was shown. */
    uint64_t interval_ns = 0;         /**< Time since the frame before, zero for the first. */
    uint64_t work_ns = 0;             /**< Replay and show time of the frame. */
    std::optional<uint64_t> gpu_ns{}; /**< GPU time of the last finished show, none without one. */
    uint32_t draw_calls = 0, vertices = 0, state_changes = 0, passes = 0;
    std::optional<uint64_t> input_age_ns{}; /**< Input poll to hand over, none before a poll. */
    uint64_t queue_ns = 0;                  /**< Hand over to the presenter thread taking it. */
    uint64_t replay_ns = 0;                 /**< Taking it to the start of the show. */
    uint64_t drain_ns = 0;                  /**< The wait for the device after the swap. */
};

/** The last frames shown, in a fixed array, so recording one never allocates. */
class FrameRing {
  public:
    /** Records a frame, filling its interval. Returns true when the interval is a spike. */
    bool push(FrameRecord record) noexcept;
    /** Counts the records held, at most kFrameRingSize. */
    size_t size() const noexcept {
        return size_t(std::min<uint64_t>(frames_, kFrameRingSize));
    }
    /** Reads a held record, zero the oldest. The index is below size(). */
    const FrameRecord &at(size_t index) const noexcept {
        return records_[size_t((frames_ - size() + index) % kFrameRingSize)];
    }
    /** Counts every frame ever recorded. */
    uint64_t frames() const noexcept {
        return frames_;
    }
    /** Counts every spike ever recorded. */
    uint64_t spikes() const noexcept {
        return spikes_;
    }
    /** Writes one line with the interval and GPU percentiles of the held frames, and one with the
     *  latency of each stage from the input poll to the finished swap. */
    void report(std::FILE *out) const;

  private:
    std::array<FrameRecord, kFrameRingSize> records_{};
    uint64_t frames_ = 0, spikes_ = 0, last_at_ = 0;
};

/** Host time spent inside one presented field, split by who spent it. The kernel fills one per
 * field it shows. The guest share is what is left of the interval once the measured parts are taken
 * out. */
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
    uint64_t gpu_ns = 0;    // GPU time of the present, read from the device timer
    bool gpu_timer = false; // whether the device had a timer, so zero is not mistaken for none
};

/** Running totals the GS, the scheduler and the field boundary add to while a telemetry run is on.
 *  The kernel takes and clears them at each field boundary. Only the running guest thread writes
 *  them. */
struct TelemetryCounters {
    bool on = false;
    uint64_t gs_ns = 0, present_ns = 0, audio_ns = 0, idle_ns = 0, readout_ns = 0, excluded_ns = 0;
    uint64_t gpu_ns = 0;
    bool gpu_timer = false;
    /** Hands out the totals as one field cost and clears them for the next field. */
    FieldCost take(uint64_t at_ns, uint32_t owed) {
        const FieldCost cost{at_ns, gs_ns,      present_ns,  audio_ns, idle_ns,
                             owed,  readout_ns, excluded_ns, gpu_ns,   gpu_timer};
        gs_ns = present_ns = audio_ns = idle_ns = readout_ns = excluded_ns = gpu_ns = 0;
        gpu_timer = false;
        return cost;
    }
};
/** The one set of telemetry totals of the process. */
TelemetryCounters &telemetry_counters();

/** The fields of the startup window that the telemetry reports apart from the steady state. */
inline constexpr size_t kStartupFields = 600;

/** Worst frame CPU and render time of a run, kept apart for the startup window and the steady state
 *  after it. CPU is the guest program plus the audio mix. Render is GS rasterizing plus the display
 *  readout and present. */
class FrameTelemetry {
  public:
    /** Starts a recording of fields of period_ns, with the first startup_fields as the startup
     *  window. */
    explicit FrameTelemetry(uint64_t period_ns, size_t startup_fields = kStartupFields) noexcept
        : period_(period_ns), startup_fields_(startup_fields) {}
    /** Changes the field period the hitch test uses, ignoring zero. */
    void set_period(uint64_t period_ns) {
        if (period_ns) {
            period_ = period_ns;
        }
    }
    /** Takes the costs spent since the previous boundary. The first call only anchors the clock. */
    void field(const FieldCost &cost);
    /** The statistics of one window of fields. */
    struct Window {
        size_t fields = 0;
        FrameStats interval, cpu, render;
        FrameStats gs, readout, host; // render split: rasterizing, GS memory readout, host present
        uint64_t hitches = 0;         // intervals longer than one and a half field periods
        uint64_t bursts = 0;          // boundaries that owed more than one field
        FrameStats gpu;               // GPU time of the present, over the fields that have one
        bool gpu_timer = false;       // whether any field had a GPU time
    };
    /** Summarizes the startup window. */
    Window startup() const {
        return window(0, std::min(samples_.size(), startup_fields_));
    }
    /** Summarizes the fields after the startup window. */
    Window steady() const {
        return window(std::min(samples_.size(), startup_fields_), samples_.size());
    }
    /** Counts the fields recorded. */
    size_t fields() const {
        return samples_.size();
    }
    /** Writes one line per window: "telemetry: window=startup fields=N worst_cpu_ms=... ". */
    void report(std::FILE *out) const;

  private:
    /** The split cost of one recorded field. */
    struct Sample {
        uint64_t interval, cpu, render, gs, readout, host;
        uint32_t owed;
        uint64_t gpu;
        bool gpu_timer;
    };
    /** Summarizes the samples from first up to but not including last. */
    Window window(size_t first, size_t last) const;
    uint64_t period_;
    size_t startup_fields_;
    uint64_t last_at_ = 0;
    std::vector<Sample> samples_;
};
} // namespace dfs::sys
