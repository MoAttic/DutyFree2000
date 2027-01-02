// SPDX-License-Identifier: GPL-3.0-or-later
/** The benchmark of the Tiny target: a fixed scene in the shape of a match, drawn and shown on the
 *  processor alone. It needs no disc, window or GPU. The scene moves by the number of the frame and
 *  never by the clock, so every run draws the same pictures and only their times differ. The Tiny
 *  harness of MoTech times the frames. */
#pragma once
#include "sys/sys_benchmark.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_workers.h"
#include <cstdint>

namespace df {
/** The frames of a run that nobody asked for more of. */
inline constexpr uint32_t kTinyFrames = 720;
/** The processor time over all threads that a picture may take: 60 pictures a second at 1080p
 *  inside a quarter of one core of a CT 1310. The verdict counts only on that machine. */
inline constexpr double kTinyCpuBudgetMs = 4.2;

/** What a run draws. */
struct TinyBench {
    uint32_t frames = kTinyFrames; /**< Frames drawn, the warm ones included. */
    size_t warm_frames = dfs::sys::kBenchmarkWarmFrames; /**< Frames drawn before the measure. */
    dfs::sys::Size output = dfs::sys::kAssumedOutput; /**< The picture that a window would take. */
    int scale_percent = dfs::sys::kRenderScaleNativePercent; /**< The Render Scale. */
    uint32_t threads = dfs::sys::processor_workers(); /**< Threads that draw, the caller too. */
    double cpu_budget_ms = kTinyCpuBudgetMs;          /**< The processor time a picture may take. */
};

/** Draws the scene and measures it on a host. The pictures of the result are a hash over the first
 *  and the last picture. Throws std::invalid_argument when the run has no frame to measure or a
 *  size below one pixel. */
MoTechTinyResult run_tiny_bench(const TinyBench &bench,
                                const MoTechTinyHost &host = dfs::sys::benchmark_host());
} // namespace df
