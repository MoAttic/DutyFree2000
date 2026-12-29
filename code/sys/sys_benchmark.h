// SPDX-License-Identifier: GPL-3.0-or-later
/** The numbers of a benchmark run: the rate and the time of the frames that were shown, what they
 *  cost the processor and the GPU, and the memory the process held at its peak. */
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dfs::sys {
/** The frames at the start of a run that a benchmark leaves out, while caches and stores fill. */
inline constexpr size_t kBenchmarkWarmFrames = 120;

/** What a run measured. A frame time is the time from one shown frame to the next. */
struct BenchmarkResult {
    size_t frames = 0;      /**< Frame times measured. */
    double min_fps = 0;     /**< The rate of the longest frame time. */
    double average_fps = 0; /**< The frames over the time they took together. */
    double low_fps = 0; /**< The rate of the mean of the longest 1 percent, at least one frame. */
    double p50_ms = 0, p95_ms = 0, p99_ms = 0;
    double cpu_ms = 0;                  /**< Processor time of all threads for each frame. */
    std::optional<double> gpu_ms;       /**< Mean GPU time of a frame, none without a GPU timer. */
    std::optional<double> peak_ram_mib; /**< Peak resident memory, none where the host has none. */
};

/** Takes the frames of a run as they are shown. */
class BenchmarkRun {
  public:
    /** Leaves out the first warm_frames frames. */
    explicit BenchmarkRun(size_t warm_frames = kBenchmarkWarmFrames) : warm_(warm_frames) {}
    /** Takes a frame shown at at_ns, with the processor time the process has used until then and
     *  the GPU time of the frame. */
    void frame(uint64_t at_ns, uint64_t cpu_ns, std::optional<uint64_t> gpu_ns);
    /** Sums the run up, none when it showed too few frames for one frame time. */
    std::optional<BenchmarkResult> result(std::optional<uint64_t> peak_ram_bytes) const;

  private:
    size_t warm_;
    size_t seen_ = 0;
    uint64_t last_at_ = 0, first_cpu_ = 0, last_cpu_ = 0;
    uint64_t gpu_ns_ = 0;
    size_t gpu_frames_ = 0;
    std::vector<uint64_t> frame_ns_;
};

/** The report line of a run. A number the host does not have reads unavailable, never zero. */
std::string benchmark_line(const BenchmarkResult &result);

/** The processor time all threads of the process have used, in nanoseconds. */
uint64_t process_cpu_ns();
/** The peak resident memory of the process in bytes, none where the host does not tell. */
std::optional<uint64_t> process_peak_ram_bytes();
} // namespace dfs::sys
