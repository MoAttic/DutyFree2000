// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_frame.h"
#include <algorithm>
#include <cmath>

namespace dfs::sys {

FrameStats frame_stats(std::vector<uint64_t> frame_ns, double spike_factor) {
    FrameStats out;
    if (frame_ns.empty()) return out;
    double sum = 0;
    for (auto v : frame_ns) sum += double(v);
    const double mean = sum / double(frame_ns.size());
    double var = 0;
    for (auto v : frame_ns) var += (double(v) - mean) * (double(v) - mean);
    out.jitter_ns = std::sqrt(var / double(frame_ns.size()));
    std::sort(frame_ns.begin(), frame_ns.end());
    auto at = [&](double q) { return frame_ns[std::min(frame_ns.size() - 1, size_t(q * double(frame_ns.size())))]; };
    out.p50 = at(0.50);
    out.p95 = at(0.95);
    out.p99 = at(0.99);
    out.max = frame_ns.back();
    for (auto v : frame_ns) out.spikes += double(v) > spike_factor * double(out.p50);
    return out;
}

uint32_t VblankClock::due(uint64_t now_ns) {
    if (!next_) {
        next_ = now_ns + period_;
        return 0;
    }
    if (now_ns < next_) return 0;
    const uint64_t owed = 1 + (now_ns - next_) / period_;
    if (owed > max_catch_up_) {
        next_ = now_ns + period_;
        return max_catch_up_;
    }
    next_ += owed * period_;
    return static_cast<uint32_t>(owed);
}

void FrameProfile::frame(uint64_t now_ns, uint64_t work_ns) {
    if (last_) intervals_.push_back(now_ns - last_);
    last_ = now_ns;
    work_.push_back(work_ns);
}

void FrameProfile::report(std::FILE *out, const char *label) const {
    const FrameStats i = intervals(), w = work();
    uint64_t elapsed = 0;
    for (auto v : intervals_) elapsed += v;
    const double rate = elapsed ? double(intervals_.size()) * 1e9 / double(elapsed) : 0.0;
    std::fprintf(out,
                 "frames: %s n=%zu rate_hz=%.2f interval_us p50=%llu p95=%llu p99=%llu max=%llu spikes=%llu jitter=%.0f "
                 "work_us p50=%llu p95=%llu p99=%llu max=%llu\n",
                 label, frames(), rate, (unsigned long long)(i.p50 / 1000), (unsigned long long)(i.p95 / 1000),
                 (unsigned long long)(i.p99 / 1000), (unsigned long long)(i.max / 1000), (unsigned long long)i.spikes,
                 i.jitter_ns / 1000.0, (unsigned long long)(w.p50 / 1000), (unsigned long long)(w.p95 / 1000),
                 (unsigned long long)(w.p99 / 1000), (unsigned long long)(w.max / 1000));
}
}  // namespace dfs::sys
