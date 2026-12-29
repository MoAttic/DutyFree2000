// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_benchmark.h"
#include "sys_frame.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <functional>
#include <numeric>
#ifndef _WIN32
#include <sys/resource.h>
#endif
extern "C" {
#include <motech/text.h>
}

namespace dfs::sys {
namespace {
constexpr double kNsPerMillisecondF = 1e6;
constexpr double kNsPerSecondF = 1e9;
constexpr double kBytesPerMib = 1024.0 * 1024.0;
/** One frame in so many is among the lowest 1 percent. */
constexpr size_t kLowShare = 100;
/** Room for the report line and for one number in it. */
constexpr size_t kLineBytes = 384;
constexpr size_t kNumberBytes = 32;

/** The rate of a frame time. */
double rate_of(double frame_ns) {
    return frame_ns > 0.0 ? kNsPerSecondF / frame_ns : 0.0;
}

/** The mean of the longest 1 percent of the frame times, at least one. */
double low_mean(std::vector<uint64_t> frame_ns) {
    const size_t count = (frame_ns.size() + kLowShare - 1) / kLowShare;
    const auto end = frame_ns.begin() + static_cast<std::ptrdiff_t>(count);
    std::partial_sort(frame_ns.begin(), end, frame_ns.end(), std::greater<>());
    return std::accumulate(frame_ns.begin(), end, 0.0) / double(count);
}

/** Writes a number, or that there is none. */
std::array<char, kNumberBytes> number_text(const std::optional<double> &number) {
    std::array<char, kNumberBytes> text{"unavailable"};
    if (number) {
        motech_text_message(text.data(), text.size(), "%.3f", *number);
    }
    return text;
}
} // namespace

/** Keeps the time since the frame before once the warm frames are over. */
void BenchmarkRun::frame(uint64_t at_ns, uint64_t cpu_ns, std::optional<uint64_t> gpu_ns) {
    ++seen_;
    if (seen_ <= warm_ || seen_ == 1) {
        last_at_ = at_ns;
        first_cpu_ = last_cpu_ = cpu_ns;
        return;
    }
    frame_ns_.push_back(at_ns - std::min(at_ns, last_at_));
    last_at_ = at_ns;
    last_cpu_ = cpu_ns;
    if (gpu_ns) {
        gpu_ns_ += *gpu_ns;
        ++gpu_frames_;
    }
}

/** Sums the frame times up. */
std::optional<BenchmarkResult> BenchmarkRun::result(std::optional<uint64_t> peak_ram_bytes) const {
    if (frame_ns_.empty()) {
        return std::nullopt;
    }
    const FrameStats stats = frame_stats(frame_ns_);
    const double frames = double(frame_ns_.size());
    const double total = std::accumulate(frame_ns_.begin(), frame_ns_.end(), 0.0);
    BenchmarkResult out;
    out.frames = frame_ns_.size();
    out.min_fps = rate_of(double(stats.max));
    out.average_fps = rate_of(total / frames);
    out.low_fps = rate_of(low_mean(frame_ns_));
    out.p50_ms = double(stats.p50) / kNsPerMillisecondF;
    out.p95_ms = double(stats.p95) / kNsPerMillisecondF;
    out.p99_ms = double(stats.p99) / kNsPerMillisecondF;
    out.cpu_ms = double(last_cpu_ - first_cpu_) / frames / kNsPerMillisecondF;
    if (gpu_frames_ > 0) {
        out.gpu_ms = double(gpu_ns_) / double(gpu_frames_) / kNsPerMillisecondF;
    }
    if (peak_ram_bytes) {
        out.peak_ram_mib = double(*peak_ram_bytes) / kBytesPerMib;
    }
    return out;
}

/** Writes every number under its name. */
std::string benchmark_line(const BenchmarkResult &r) {
    const auto gpu = number_text(r.gpu_ms);
    const auto ram = number_text(r.peak_ram_mib);
    std::array<char, kLineBytes> line{};
    motech_text_message(line.data(), line.size(),
                        "benchmark: frames=%zu min_fps=%.2f average_fps=%.2f low1_fps=%.2f "
                        "frame_ms p50=%.3f p95=%.3f p99=%.3f cpu_ms=%.3f gpu_ms=%s "
                        "peak_ram_mib=%s\n",
                        r.frames, r.min_fps, r.average_fps, r.low_fps, r.p50_ms, r.p95_ms, r.p99_ms,
                        r.cpu_ms, gpu.data(), ram.data());
    return line.data();
}

/** Reads the processor clock of the process. */
uint64_t process_cpu_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now) != 0) {
        return 0;
    }
    return uint64_t(now.tv_sec) * uint64_t(kNsPerSecondF) + uint64_t(now.tv_nsec);
}

/** Asks the kernel for the peak, which Linux counts in KiB. */
std::optional<uint64_t> process_peak_ram_bytes() {
#ifdef _WIN32
    return std::nullopt;
#else
    constexpr uint64_t kUnit = 1024;
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss <= 0) {
        return std::nullopt;
    }
    return uint64_t(usage.ru_maxrss) * kUnit;
#endif
}
} // namespace dfs::sys
