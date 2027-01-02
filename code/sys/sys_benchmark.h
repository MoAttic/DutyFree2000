// SPDX-License-Identifier: GPL-3.0-or-later
/** The frames of a game run and what this host tells a benchmark. The sums, the report and the
 *  Tiny harness are those of MoTech. */
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
extern "C" {
#include <tiny.h>
}

namespace dfs::sys {
/** The frames at the start of a run that a benchmark leaves out, while caches and stores fill. */
inline constexpr size_t kBenchmarkWarmFrames = 120;

/** Takes the frames of a run as they are shown. A frame time is the time from one shown frame to
 *  the next. */
class BenchmarkRun {
  public:
    /** Leaves out the first warm_frames frames. */
    explicit BenchmarkRun(size_t warm_frames = kBenchmarkWarmFrames) : warm_(warm_frames) {}
    /** Takes a frame shown at at_ns, with the processor time the process has used until then and
     *  the GPU time of the frame. */
    void frame(uint64_t at_ns, uint64_t cpu_ns, std::optional<uint64_t> gpu_ns);
    /** Sums the run up, none when it showed too few frames for one frame time. */
    std::optional<MoTechTinyNumbers> result(std::optional<uint64_t> peak_ram_bytes) const;

  private:
    size_t warm_;
    size_t seen_ = 0;
    uint64_t last_at_ = 0, first_cpu_ = 0, last_cpu_ = 0;
    uint64_t gpu_ns_ = 0;
    size_t gpu_frames_ = 0;
    std::vector<uint64_t> frame_ns_;
};

/** The report line of a run. A number the host does not have reads unavailable, never zero. Throws
 *  std::logic_error when the numbers hold stages, which the game does not name. */
std::string benchmark_line(const MoTechTinyNumbers &numbers);

/** The processor time all threads of the process have used, in nanoseconds. */
uint64_t process_cpu_ns();
/** The peak resident memory of the process in bytes, none where the host does not tell. */
std::optional<uint64_t> process_peak_ram_bytes();
/** The host of a Tiny run: the clocks and the peak memory of this machine. It measures no load. */
MoTechTinyHost benchmark_host();
} // namespace dfs::sys
