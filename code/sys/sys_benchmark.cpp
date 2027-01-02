// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_benchmark.h"
#include "sys_public.h"
#include <algorithm>
#include <array>
#include <ctime>
#include <stdexcept>
#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace dfs::sys {
namespace {
constexpr double kNsPerMillisecondF = 1e6;
constexpr uint64_t kNsPerSecond = 1'000'000'000;
constexpr double kBytesPerMib = 1024.0 * 1024.0;
/** Room for the report line. */
constexpr size_t kLineBytes = 512;

/** The peak memory as the harness asks for it. */
uint64_t harness_peak_bytes() {
    return process_peak_ram_bytes().value_or(0);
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

/** Sums the frame times up with the harness and adds what the run and the host measured. */
std::optional<MoTechTinyNumbers>
BenchmarkRun::result(std::optional<uint64_t> peak_ram_bytes) const {
    std::vector<uint64_t> sorted = frame_ns_;
    MoTechTinyNumbers out{};
    if (!motech_tiny_sum(sorted.data(), sorted.size(), &out)) {
        return std::nullopt;
    }
    out.cpu_ms = double(last_cpu_ - first_cpu_) / double(out.frames) / kNsPerMillisecondF;
    out.has_gpu = gpu_frames_ > 0;
    if (out.has_gpu) {
        out.gpu_ms = double(gpu_ns_) / double(gpu_frames_) / kNsPerMillisecondF;
    }
    out.has_peak = peak_ram_bytes.has_value();
    if (peak_ram_bytes) {
        out.peak_mib = double(*peak_ram_bytes) / kBytesPerMib;
    }
    return out;
}

/** Writes the line of the harness. */
std::string benchmark_line(const MoTechTinyNumbers &numbers) {
    std::array<char, kLineBytes> line{};
    if (!motech_tiny_report(&numbers, nullptr, line.data(), line.size())) {
        throw std::logic_error("The benchmark report cannot be written");
    }
    return line.data();
}

/** Reads the processor clock of the process. */
uint64_t process_cpu_ns() {
    timespec now{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &now) != 0) {
        return 0;
    }
    return uint64_t(now.tv_sec) * kNsPerSecond + uint64_t(now.tv_nsec);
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

/** Leaves the peak out where the host does not tell it, and always the load. */
MoTechTinyHost benchmark_host() {
    MoTechTinyHost host{};
    host.now_ns = monotonic_ns;
    host.cpu_ns = process_cpu_ns;
    host.peak_bytes = process_peak_ram_bytes() ? harness_peak_bytes : nullptr;
    return host;
}
} // namespace dfs::sys
