// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_frame.h"
#include <algorithm>
#include <cmath>

namespace dfs::sys {

FrameStats frame_stats(std::vector<uint64_t> frame_ns, double spike_factor) {
    FrameStats out;
    if (frame_ns.empty())
        return out;
    double sum = 0;
    for (auto v : frame_ns)
        sum += double(v);
    const double mean = sum / double(frame_ns.size());
    double var = 0;
    for (auto v : frame_ns)
        var += (double(v) - mean) * (double(v) - mean);
    out.jitter_ns = std::sqrt(var / double(frame_ns.size()));
    std::sort(frame_ns.begin(), frame_ns.end());
    auto at = [&](double q) {
        return frame_ns[std::min(frame_ns.size() - 1, size_t(q * double(frame_ns.size())))];
    };
    out.p50 = at(0.50);
    out.p95 = at(0.95);
    out.p99 = at(0.99);
    out.max = frame_ns.back();
    for (auto v : frame_ns)
        out.spikes += double(v) > spike_factor * double(out.p50);
    return out;
}

uint32_t VblankClock::due(uint64_t now_ns) {
    if (!next_) {
        next_ = now_ns + period_;
        return 0;
    }
    if (now_ns < next_)
        return 0;
    const uint64_t owed = 1 + (now_ns - next_) / period_;
    if (owed > max_catch_up_) {
        next_ = now_ns + period_;
        return max_catch_up_;
    }
    next_ += owed * period_;
    return static_cast<uint32_t>(owed);
}

void FrameProfile::frame(uint64_t now_ns, uint64_t work_ns) {
    if (last_)
        intervals_.push_back(now_ns - last_);
    last_ = now_ns;
    work_.push_back(work_ns);
}

void FrameProfile::report(std::FILE *out, const char *label) const {
    const FrameStats i = intervals(), w = work();
    uint64_t elapsed = 0;
    for (auto v : intervals_)
        elapsed += v;
    const double rate = elapsed ? double(intervals_.size()) * 1e9 / double(elapsed) : 0.0;
    std::fprintf(out,
                 "frames: %s n=%zu rate_hz=%.2f interval_us p50=%llu p95=%llu p99=%llu max=%llu "
                 "spikes=%llu jitter=%.0f "
                 "work_us p50=%llu p95=%llu p99=%llu max=%llu\n",
                 label, frames(), rate, (unsigned long long)(i.p50 / 1000),
                 (unsigned long long)(i.p95 / 1000), (unsigned long long)(i.p99 / 1000),
                 (unsigned long long)(i.max / 1000), (unsigned long long)i.spikes,
                 i.jitter_ns / 1000.0, (unsigned long long)(w.p50 / 1000),
                 (unsigned long long)(w.p95 / 1000), (unsigned long long)(w.p99 / 1000),
                 (unsigned long long)(w.max / 1000));
}

TelemetryCounters &telemetry_counters() {
    static TelemetryCounters counters;
    return counters;
}

void FrameTelemetry::field(const FieldCost &cost) {
    // The first boundary only anchors the clock. It has no interval to split.
    if (!last_at_ || cost.at_ns <= last_at_) {
        last_at_ = cost.at_ns;
        return;
    }
    const uint64_t interval = cost.at_ns - last_at_;
    last_at_ = cost.at_ns;
    const uint64_t render = cost.gs_ns + cost.present_ns;
    // The guest share is the interval less the measured render and idle time. Audio is part of the
    // CPU share.
    const uint64_t taken = render + cost.idle_ns;
    const uint64_t cpu = interval > taken ? interval - taken : 0;
    const uint64_t readout = std::min(cost.readout_ns, cost.present_ns);
    samples_.push_back(
        {interval, cpu, render, cost.gs_ns, readout, cost.present_ns - readout, cost.owed});
}

FrameTelemetry::Window FrameTelemetry::window(size_t first, size_t last) const {
    Window out;
    if (first >= last)
        return out;
    std::vector<uint64_t> interval, cpu, render, gs, readout, host;
    for (auto *v : {&interval, &cpu, &render, &gs, &readout, &host})
        v->reserve(last - first);
    for (size_t i = first; i < last; ++i) {
        const auto &s = samples_[i];
        interval.push_back(s.interval);
        cpu.push_back(s.cpu);
        render.push_back(s.render);
        gs.push_back(s.gs);
        readout.push_back(s.readout);
        host.push_back(s.host);
        out.hitches += s.interval * 2 > period_ * 3;
        out.bursts += s.owed > 1;
    }
    out.fields = last - first;
    out.interval = frame_stats(std::move(interval));
    out.cpu = frame_stats(std::move(cpu));
    out.render = frame_stats(std::move(render));
    out.gs = frame_stats(std::move(gs));
    out.readout = frame_stats(std::move(readout));
    out.host = frame_stats(std::move(host));
    return out;
}

void FrameTelemetry::report(std::FILE *out) const {
    auto ms = [](uint64_t ns) { return double(ns) / 1e6; };
    const struct {
        const char *name;
        Window w;
    } windows[] = {{"startup", startup()}, {"steady", steady()}};
    for (const auto &[name, w] : windows) {
        std::fprintf(
            out,
            "telemetry: window=%s fields=%zu worst_cpu_ms=%.3f p99_cpu_ms=%.3f p50_cpu_ms=%.3f "
            "worst_render_ms=%.3f p99_render_ms=%.3f p50_render_ms=%.3f worst_frame_ms=%.3f "
            "p99_frame_ms=%.3f hitches=%llu bursts=%llu gs_ms p50=%.3f p99=%.3f max=%.3f "
            "readout_ms p50=%.3f p99=%.3f max=%.3f host_present_ms p50=%.3f p99=%.3f max=%.3f\n",
            name, w.fields, ms(w.cpu.max), ms(w.cpu.p99), ms(w.cpu.p50), ms(w.render.max),
            ms(w.render.p99), ms(w.render.p50), ms(w.interval.max), ms(w.interval.p99),
            (unsigned long long)w.hitches, (unsigned long long)w.bursts, ms(w.gs.p50), ms(w.gs.p99),
            ms(w.gs.max), ms(w.readout.p50), ms(w.readout.p99), ms(w.readout.max), ms(w.host.p50),
            ms(w.host.p99), ms(w.host.max));
    }
}
} // namespace dfs::sys
