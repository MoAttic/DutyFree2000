// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_frame.h"
#include "sys_report.h"
#include <algorithm>
#include <array>
#include <cmath>
extern "C" {
#include <motech/text.h>
}

namespace dfs::sys {
namespace {
/** The bytes of the GPU part of a report line. */
constexpr size_t kGpuTextBytes = 96;
/** Converts nanoseconds to microseconds and to milliseconds for the report lines. */
constexpr uint64_t kNsPerMicrosecond = 1000;
constexpr double kNsPerMillisecondF = 1e6;
constexpr double kNsPerMicrosecondF = 1e3;
constexpr double kNsPerSecondF = 1e9;
/** A hitch is an interval longer than 3 over 2 field periods. */
constexpr uint64_t kHitchNumerator = 3;
constexpr uint64_t kHitchDenominator = 2;

/** Reads the value a quantile of a sorted run sits at. */
uint64_t quantile(const std::vector<uint64_t> &sorted, double q) {
    return sorted[std::min(sorted.size() - 1, size_t(q * double(sorted.size())))];
}

/** Casts a counter for printing with the unsigned long long conversion. */
unsigned long long wide(uint64_t value) {
    return static_cast<unsigned long long>(value);
}

/** Converts nanoseconds to milliseconds. */
double to_ms(uint64_t ns) {
    return double(ns) / kNsPerMillisecondF;
}

/** Writes the percentiles of one latency stage, or the word unavailable without a sample. */
void write_stage(std::FILE *out, const char *name, std::vector<uint64_t> samples) {
    if (samples.empty()) {
        dfs_write_text(out, " %s_ms unavailable", name);
        return;
    }
    const FrameStats s = frame_stats(std::move(samples));
    dfs_write_text(out, " %s_ms p50=%.3f p99=%.3f", name, to_ms(s.p50), to_ms(s.p99));
}
} // namespace

/** See the header: percentiles, spikes and spread of a run of frames. */
FrameStats frame_stats(std::vector<uint64_t> frame_ns, double spike_factor) {
    FrameStats out;
    if (frame_ns.empty()) {
        return out;
    }
    double sum = 0;
    for (auto v : frame_ns) {
        sum += double(v);
    }
    const double mean = sum / double(frame_ns.size());
    double var = 0;
    for (auto v : frame_ns) {
        var += (double(v) - mean) * (double(v) - mean);
    }
    out.jitter_ns = std::sqrt(var / double(frame_ns.size()));
    std::sort(frame_ns.begin(), frame_ns.end());
    out.p50 = quantile(frame_ns, kPercentile50);
    out.p95 = quantile(frame_ns, kPercentile95);
    out.p99 = quantile(frame_ns, kPercentile99);
    out.max = frame_ns.back();
    for (auto v : frame_ns) {
        out.spikes += double(v) > spike_factor * double(out.p50);
    }
    return out;
}

/** See the header: records the interval since the last frame and the work of this one. */
void FrameProfile::frame(uint64_t now_ns, uint64_t work_ns) {
    if (last_) {
        intervals_.push_back(now_ns - last_);
    }
    last_ = now_ns;
    work_.push_back(work_ns);
}

/** See the header: one line of interval and work percentiles in microseconds. */
void FrameProfile::report(std::FILE *out, const char *label) const {
    const FrameStats i = intervals(), w = work();
    uint64_t elapsed = 0;
    for (auto v : intervals_) {
        elapsed += v;
    }
    const double rate = elapsed ? double(intervals_.size()) * kNsPerSecondF / double(elapsed) : 0.0;
    dfs_write_text(out,
                   "frames: %s n=%zu rate_hz=%.2f interval_us p50=%llu p95=%llu p99=%llu max=%llu "
                   "spikes=%llu jitter=%.0f "
                   "work_us p50=%llu p95=%llu p99=%llu max=%llu\n",
                   label, frames(), rate, wide(i.p50 / kNsPerMicrosecond),
                   wide(i.p95 / kNsPerMicrosecond), wide(i.p99 / kNsPerMicrosecond),
                   wide(i.max / kNsPerMicrosecond), wide(i.spikes),
                   i.jitter_ns / kNsPerMicrosecondF, wide(w.p50 / kNsPerMicrosecond),
                   wide(w.p95 / kNsPerMicrosecond), wide(w.p99 / kNsPerMicrosecond),
                   wide(w.max / kNsPerMicrosecond));
}

/** See the header: fills the interval and takes the oldest slot. */
bool FrameRing::push(FrameRecord record) noexcept {
    record.interval_ns = last_at_ && record.at_ns > last_at_ ? record.at_ns - last_at_ : 0;
    last_at_ = record.at_ns;
    records_[size_t(frames_ % kFrameRingSize)] = record;
    ++frames_;
    const bool spike = record.interval_ns > kSpikeIntervalNs;
    spikes_ += uint64_t(spike);
    return spike;
}

/** See the header: one summary line of the held frames. */
void FrameRing::report(std::FILE *out) const {
    std::vector<uint64_t> intervals, gpu, input_age, queued, replay, show, swap, total;
    uint64_t calls = 0;
    for (size_t i = 0; i < size(); ++i) {
        const FrameRecord &r = at(i);
        if (r.interval_ns) {
            intervals.push_back(r.interval_ns);
        }
        if (r.gpu_ns) {
            gpu.push_back(*r.gpu_ns);
        }
        calls += r.draw_calls;
        if (r.input_age_ns) {
            input_age.push_back(*r.input_age_ns);
        }
        queued.push_back(r.queue_ns);
        replay.push_back(r.replay_ns);
        show.push_back(r.work_ns);
        swap.push_back(r.swap_ns);
        if (r.total_ns) {
            total.push_back(*r.total_ns);
        }
    }
    std::array<char, kGpuTextBytes> gpu_text{"gpu_ms unavailable"};
    if (!gpu.empty()) {
        motech_text_message(gpu_text.data(), gpu_text.size(), "gpu_ms p99=%.3f",
                            to_ms(frame_stats(std::move(gpu)).p99));
    }
    const FrameStats i = frame_stats(std::move(intervals));
    dfs_write_text(out,
                   "present: frames=%llu spikes=%llu interval_ms p50=%.3f p99=%.3f max=%.3f "
                   "%s draw_calls_per_frame=%llu\n",
                   wide(frames_), wide(spikes_), to_ms(i.p50), to_ms(i.p99), to_ms(i.max),
                   gpu_text.data(), wide(size() ? calls / size() : 0));
    dfs_write_text(out, "latency:");
    write_stage(out, "input_age", std::move(input_age));
    write_stage(out, "queue", std::move(queued));
    write_stage(out, "replay", std::move(replay));
    write_stage(out, "show", std::move(show));
    write_stage(out, "swap", std::move(swap));
    write_stage(out, "total", std::move(total));
    dfs_write_text(out, "\n");
}

/** See the header: the process wide telemetry totals. */
TelemetryCounters &telemetry_counters() {
    static TelemetryCounters counters;
    return counters;
}

/** See the header: splits the interval since the last boundary into guest, render and idle shares.
 */
void FrameTelemetry::field(const FieldCost &cost) {
    // The first boundary only anchors the clock. It has no interval to split.
    if (!last_at_ || cost.at_ns <= last_at_) {
        last_at_ = cost.at_ns;
        return;
    }
    const uint64_t excluded = std::min(cost.excluded_ns, cost.at_ns - last_at_);
    const uint64_t interval = cost.at_ns - last_at_ - excluded;
    last_at_ = cost.at_ns;
    FieldCost kept = cost;
    kept.present_ns -= std::min(cost.excluded_ns, cost.present_ns);
    const uint64_t render = kept.gs_ns + kept.present_ns;
    // The guest share is the interval less the measured render and idle time. Audio is part of the
    // CPU share.
    const uint64_t taken = render + kept.idle_ns;
    const uint64_t cpu = interval > taken ? interval - taken : 0;
    const uint64_t readout = std::min(kept.readout_ns, kept.present_ns);
    samples_.push_back({interval, cpu, render, kept.gs_ns, readout, kept.present_ns - readout,
                        kept.owed, kept.gpu_ns, kept.gpu_timer});
}

/** See the header: statistics of the samples in a half open range. */
FrameTelemetry::Window FrameTelemetry::window(size_t first, size_t last) const {
    Window out;
    if (first >= last) {
        return out;
    }
    std::vector<uint64_t> interval, cpu, render, gs, readout, host, gpu;
    for (auto *v : {&interval, &cpu, &render, &gs, &readout, &host, &gpu}) {
        v->reserve(last - first);
    }
    for (size_t i = first; i < last; ++i) {
        const auto &s = samples_[i];
        interval.push_back(s.interval);
        cpu.push_back(s.cpu);
        render.push_back(s.render);
        gs.push_back(s.gs);
        readout.push_back(s.readout);
        host.push_back(s.host);
        if (s.gpu_timer) {
            gpu.push_back(s.gpu);
            out.gpu_timer = true;
        }
        out.hitches += s.interval * kHitchDenominator > period_ * kHitchNumerator;
        out.bursts += s.owed > 1;
    }
    out.fields = last - first;
    out.interval = frame_stats(std::move(interval));
    out.cpu = frame_stats(std::move(cpu));
    out.render = frame_stats(std::move(render));
    out.gs = frame_stats(std::move(gs));
    out.readout = frame_stats(std::move(readout));
    out.host = frame_stats(std::move(host));
    out.gpu = frame_stats(std::move(gpu));
    return out;
}

/** See the header: one telemetry line per window. */
void FrameTelemetry::report(std::FILE *out) const {
    const struct {
        const char *name;
        Window w;
    } windows[] = {{"startup", startup()}, {"steady", steady()}};
    for (const auto &[name, w] : windows) {
        // A window without a GPU time reports the word unavailable, never a zero.
        std::array<char, kGpuTextBytes> gpu{"gpu_ms unavailable"};
        if (w.gpu_timer) {
            motech_text_message(gpu.data(), gpu.size(), "gpu_ms p50=%.3f p99=%.3f max=%.3f",
                                to_ms(w.gpu.p50), to_ms(w.gpu.p99), to_ms(w.gpu.max));
        }
        dfs_write_text(
            out,
            "telemetry: window=%s fields=%zu worst_cpu_ms=%.3f p99_cpu_ms=%.3f p50_cpu_ms=%.3f "
            "worst_render_ms=%.3f p99_render_ms=%.3f p50_render_ms=%.3f worst_frame_ms=%.3f "
            "p99_frame_ms=%.3f hitches=%llu bursts=%llu gs_ms p50=%.3f p99=%.3f max=%.3f "
            "readout_ms p50=%.3f p99=%.3f max=%.3f host_present_ms p50=%.3f p99=%.3f max=%.3f "
            "%s\n",
            name, w.fields, to_ms(w.cpu.max), to_ms(w.cpu.p99), to_ms(w.cpu.p50),
            to_ms(w.render.max), to_ms(w.render.p99), to_ms(w.render.p50), to_ms(w.interval.max),
            to_ms(w.interval.p99), wide(w.hitches), wide(w.bursts), to_ms(w.gs.p50),
            to_ms(w.gs.p99), to_ms(w.gs.max), to_ms(w.readout.p50), to_ms(w.readout.p99),
            to_ms(w.readout.max), to_ms(w.host.p50), to_ms(w.host.p99), to_ms(w.host.max),
            gpu.data());
    }
}
} // namespace dfs::sys
