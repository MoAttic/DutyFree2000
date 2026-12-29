// SPDX-License-Identifier: GPL-3.0-or-later
/** The benchmark of the Tiny target: a fixed scene in the shape of a match, drawn and shown on the
 *  processor alone. It needs no disc, window or GPU. The scene moves by the number of the frame and
 *  never by the clock, so every run draws the same pictures and only their times differ. */
#pragma once
#include "sys/sys_benchmark.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_gpu.h"
#include "sys/sys_public.h"
#include "sys/sys_workers.h"
#include <cstdint>

namespace df {
/** The frames of a run that nobody asked for more of. */
inline constexpr uint32_t kTinyFrames = 720;

/** What a run draws. */
struct TinyBench {
    uint32_t frames = kTinyFrames; /**< Frames drawn, the warm ones included. */
    size_t warm_frames = dfs::sys::kBenchmarkWarmFrames; /**< Frames drawn before the measure. */
    dfs::sys::Size output = dfs::sys::kAssumedOutput; /**< The picture that a window would take. */
    int scale_percent = dfs::sys::kRenderScaleNativePercent; /**< The Render Scale. */
    uint32_t threads = dfs::sys::processor_workers(); /**< Threads that draw, the caller too. */
};

/** What a run gave. */
struct TinyBenchRun {
    dfs::sys::BenchmarkResult result;
    uint64_t pictures = 0;  /**< A hash over the first and the last picture. */
    uint64_t triangles = 0; /**< Triangles of the last frame. */
};

/** The clocks of a run, so a test needs none of the host. */
struct TinyClocks {
    uint64_t (*now_ns)() = dfs::sys::monotonic_ns;
    uint64_t (*cpu_ns)() = dfs::sys::process_cpu_ns;
};

/** Draws the scene. Throws std::invalid_argument when the run has no frame to measure or a size
 *  below one pixel. */
TinyBenchRun run_tiny_bench(const TinyBench &bench, const TinyClocks &clocks = {});
} // namespace df
