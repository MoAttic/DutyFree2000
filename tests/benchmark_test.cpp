// SPDX-License-Identifier: GPL-3.0-or-later
// The numbers of a benchmark, the software device that shows without a GPU and the fixed scene of
// the Tiny benchmark. The clocks are made up, those of the scene by MoTech, and no window, disc or
// GPU is used.
#include "dfs_check.h"
#include "sys/sys_benchmark.h"
#include "sys/sys_software.h"
#include "tools/df_tiny_bench.h"
#include <array>
#include <atomic>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
extern "C" {
#include <tiny_clock.h>
}

using namespace dfs;

namespace {
constexpr uint64_t kMs = 1'000'000;

bool near(double a, double b) {
    return std::abs(a - b) < 1e-6;
}

/** A run of frame times in milliseconds, each with 5 ms of processor time. */
sys::BenchmarkRun run_of(const std::vector<uint64_t> &frame_ms, size_t warm) {
    sys::BenchmarkRun run(warm);
    uint64_t at = 7 * kMs, cpu = 3 * kMs;
    run.frame(at, cpu, std::nullopt);
    for (const uint64_t ms : frame_ms) {
        at += ms * kMs;
        cpu += 5 * kMs;
        run.frame(at, cpu, std::nullopt);
    }
    return run;
}

void sums_up_the_frame_times() {
    // 200 frames: 198 of 10 ms, one of 20 ms and one of 30 ms.
    std::vector<uint64_t> frames(200, 10);
    frames[50] = 20;
    frames[120] = 30;
    const auto r = run_of(frames, 0).result(256u << 20u);
    CHECK(r && r->frames == 200);
    CHECK(near(r->least_fps, 1000.0 / 30.0));
    CHECK(near(r->average_fps, 200.0 * 1000.0 / 2030.0));
    CHECK(near(r->low_fps, 1000.0 / 25.0)); // the two longest, 20 and 30 ms
    CHECK(near(r->p50_ms, 10.0) && near(r->p95_ms, 10.0) && near(r->p99_ms, 20.0));
    CHECK(near(r->cpu_ms, 5.0));
    CHECK(!r->has_gpu && r->has_peak && near(r->peak_mib, 256.0));
}

void leaves_the_warm_frames_out() {
    const auto r = run_of({500, 500, 10, 10}, 3).result(std::nullopt);
    CHECK(r && r->frames == 2 && near(r->least_fps, 100.0) && near(r->cpu_ms, 5.0));
    CHECK(!run_of({}, 0).result(std::nullopt));
    CHECK(!run_of({10, 10}, 3).result(std::nullopt));
}

void a_missing_number_reads_unavailable() {
    const auto r = run_of({10, 10}, 0).result(std::nullopt);
    CHECK(sys::benchmark_line(*r) ==
          "benchmark: frames=2 min_fps=100.00 average_fps=100.00 low1_fps=100.00 frame_ms "
          "p50=10.000 p95=10.000 p99=10.000 cpu_ms=5.000 gpu_ms=unavailable "
          "peak_ram_mib=unavailable load=unavailable\n");
    sys::BenchmarkRun timed(0);
    timed.frame(kMs, 0, 1);
    timed.frame(2 * kMs, 0, 2 * kMs);
    timed.frame(3 * kMs, 0, 4 * kMs);
    const auto gpu = timed.result(kMs);
    CHECK(gpu && gpu->has_gpu && near(gpu->gpu_ms, 3.0));
}

void the_software_device_hands_over_the_whole_picture() {
    std::vector<uint32_t> got;
    sys::Size size{};
    size_t puts = 0;
    sys::SoftwareDevice device([&](std::span<const uint32_t> pixels, sys::Size shown) {
        got.assign(pixels.begin(), pixels.end());
        size = shown;
        ++puts;
    });
    sys::GpuList list;
    list.create_target(9, {2, 1}, false);
    const uint32_t pixels[] = {0xFF0000FFu, 0xFF00FF00u};
    list.upload_target(9, {0, 0, 2, 1}, {2, 1}, pixels);
    sys::gpu_enqueue(std::move(list));
    (void)sys::gpu_service(device.api());
    sys::GpuDisplay display;
    display.target = 9;
    display.source = {0, 0, 2, 1};
    device.show(display, {16, 9}, {}, nullptr);
    CHECK(puts == 1 && size.w == 16 && size.h == 9 && got.size() == 144);
    CHECK(got.front() == 0xFF0000FFu && got.back() == 0xFF00FF00u);
    device.show(display, {32, 18}, {}, nullptr);
    CHECK(puts == 2 && got.size() == 576);
    device.show(display, {0, 9}, {}, nullptr);
    CHECK(puts == 2);
    CHECK(!sys::gpu_time(device.api()));
}

/** Counts its calls for each part. */
struct Counted {
    std::array<std::atomic<int>, 100> calls{};
    static void work(void *context, uint32_t part) {
        ++static_cast<Counted *>(context)->calls.at(part);
    }
    /** True when each part before the end ran once for each round, and none after it. */
    bool each(size_t end, int rounds) const {
        for (size_t i = 0; i < calls.size(); ++i) {
            if (calls[i] != (i < end ? rounds : 0)) {
                return false;
            }
        }
        return true;
    }
};

void the_workers_do_every_part_once() {
    CHECK(sys::processor_workers() >= 1 && sys::processor_workers() <= MOTECH_WORKERS_MOST);
    for (const uint32_t count : {1u, 4u}) {
        sys::WorkerPool pool(count);
        const MoTechWorkers table = pool.table();
        CHECK(table.threads == count);
        Counted counted;
        for (int round = 1; round <= 20; ++round) {
            table.run(table.self, Counted::work, &counted, 37);
            CHECK(counted.each(37, round));
        }
        table.run(table.self, Counted::work, &counted, 0);
        CHECK(counted.each(37, 20));
    }
    for (const uint32_t count : {0u, MOTECH_WORKERS_MOST + 1}) {
        bool refused = false;
        try {
            const sys::WorkerPool pool(count);
        } catch (const std::invalid_argument &) {
            refused = true;
        }
        CHECK(refused);
    }
}

/** A made up host: each read of the clock is 4 ms on, and each of the processor time cpu_ms. */
MoTechTinyHost made_up_host(uint64_t cpu_ms) {
    const MoTechTinyClock clock{.now_step_ns = 4 * kMs,
                                .now_grow_ns = 0,
                                .cpu_step_ns = cpu_ms * kMs,
                                .peak_bytes = 32u << 20u,
                                .load = 0};
    return motech_tiny_clock_host(&clock);
}

void the_scene_is_the_same_every_run() {
    df::TinyBench bench;
    bench.frames = 3;
    bench.warm_frames = 1;
    bench.output = {64, 48};
    bench.scale_percent = 10;
    bench.threads = 7;
    // Three reads of the clock lie between one shown frame and the next.
    const MoTechTinyResult first = df::run_tiny_bench(bench, made_up_host(3));
    CHECK(first.numbers.frames == 2 && near(first.numbers.average_fps, 1000.0 / 12.0));
    CHECK(near(first.numbers.cpu_ms, 3.0) && first.numbers.within_budget);
    CHECK(near(first.numbers.cpu_budget_ms, df::kTinyCpuBudgetMs));
    CHECK(first.triangles > 8000 && first.pictures != 0);
    CHECK(!df::run_tiny_bench(bench, made_up_host(5)).numbers.within_budget);
    bench.threads = 1;
    CHECK(df::run_tiny_bench(bench, made_up_host(3)).pictures == first.pictures);
    bench.frames = 4;
    CHECK(df::run_tiny_bench(bench, made_up_host(3)).pictures != first.pictures);
    for (const auto &[frames, warm] : {std::pair{2u, 1u}, std::pair{3u, 0u}}) {
        bench.frames = frames;
        bench.warm_frames = warm;
        bool refused = false;
        try {
            (void)df::run_tiny_bench(bench, made_up_host(3));
        } catch (const std::invalid_argument &) {
            refused = true;
        }
        CHECK(refused);
    }
}
} // namespace

int main() {
    test_begin();
    sums_up_the_frame_times();
    leaves_the_warm_frames_out();
    a_missing_number_reads_unavailable();
    the_software_device_hands_over_the_whole_picture();
    the_workers_do_every_part_once();
    the_scene_is_the_same_every_run();
    return test_finish();
}
