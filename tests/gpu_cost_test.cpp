// SPDX-License-Identifier: GPL-3.0-or-later
// The numbers a GPU cost bar reads out of the reports: the field interval and rate of the frames
// line, the GPU time p99 of the telemetry line and the unsupported counters of the GS report. The
// times are made up and no disc, window or GPU is used.
#include "dfs_check.h"
#include "fakes/report_reader.h"
#include "renderer/r_gs_gpu.h"
#include "sys/sys_frame.h"
#include <array>
#include <cstring>
#include <string>

using namespace dfs;

namespace {
constexpr uint64_t kFieldNs = 16'683'000, kLongNs = 25'000'000, kStartNs = 1'000'000'000;
constexpr uint64_t kGpuNs = 2'000'000, kSlowGpuNs = 6'000'000;
constexpr size_t kFields = 200;
constexpr size_t kReportBytes = 4096;

/** Collects what a report writes, in memory. */
template <class Report> std::string written(Report &&report) {
    std::array<char, kReportBytes> text{};
    std::FILE *out = fmemopen(text.data(), text.size() - 1, "w");
    CHECK(out != nullptr);
    report(out);
    std::fclose(out);
    return text.data();
}

/** The frames line of fields of which the last `late` were long. */
std::string frames_line(size_t late) {
    sys::FrameProfile profile;
    uint64_t now = kStartNs;
    profile.frame(now, 0);
    for (size_t i = 0; i < kFields; ++i) {
        now += i < kFields - late ? kFieldNs : kLongNs;
        profile.frame(now, 0);
    }
    return written([&](std::FILE *out) { profile.report(out, "vblank"); });
}

/** The steady telemetry line of fields of which the last `slow` took long on the GPU. */
std::string steady_line(size_t slow, bool timer) {
    sys::FrameTelemetry telemetry(kFieldNs, 1);
    sys::FieldCost cost;
    cost.gpu_timer = timer;
    for (size_t i = 0; i < kFields + 2; ++i) { // the anchor and the one startup field come first
        cost.at_ns = kStartNs + i * kFieldNs;
        cost.gpu_ns = i < kFields + 2 - slow ? kGpuNs : kSlowGpuNs;
        telemetry.field(cost);
    }
    const std::string text = written([&](std::FILE *out) { telemetry.report(out); });
    const size_t at = text.find("window=steady ");
    CHECK(at != std::string::npos);
    return at == std::string::npos ? std::string() : text.substr(at);
}

void frames_line_holds_the_rate_and_interval() {
    const std::string line = frames_line(0);
    CHECK(line.starts_with("frames: vblank n=201 rate_hz=59.94 "));
    CHECK(std::strstr(line.c_str(), " p99=16683 max=16683 ") != nullptr);
}

void interval_p99_ignores_one_late_field_in_200() {
    CHECK(std::strstr(frames_line(1).c_str(), " p99=16683 max=25000 ") != nullptr);
}

void interval_p99_shows_three_late_fields_in_200() {
    CHECK(std::strstr(frames_line(3).c_str(), " p99=25000 max=25000 ") != nullptr);
}

void telemetry_gives_the_gpu_p99() {
    const test::GpuP99 fast = test::parse_gpu_p99(steady_line(1, true).c_str());
    CHECK(fast.reading == test::GpuReading::Value && fast.ms == 2.0);
    const test::GpuP99 slow = test::parse_gpu_p99(steady_line(3, true).c_str());
    CHECK(slow.reading == test::GpuReading::Value && slow.ms == 6.0);
}

void telemetry_without_a_timer_reads_unavailable() {
    CHECK(test::parse_gpu_p99(steady_line(0, false).c_str()).reading ==
          test::GpuReading::Unavailable);
}

void gs_report_names_every_unsupported_counter() {
    const std::string report = written([](std::FILE *out) { renderer::gs_gpu_report(out); });
    for (const char *name :
         {"unsupported_blend", "unsupported_mask", "unsupported_date", "unsupported_pabe",
          "unsupported_colclamp", "unsupported_alias", "unsupported_texture"}) {
        uint64_t value = 1;
        CHECK(test::parse_counter(report.c_str(), name, value) && value == 0);
    }
}
} // namespace

int main() {
    test_begin();
    frames_line_holds_the_rate_and_interval();
    interval_p99_ignores_one_late_field_in_200();
    interval_p99_shows_three_late_fields_in_200();
    telemetry_gives_the_gpu_p99();
    telemetry_without_a_timer_reads_unavailable();
    gs_report_names_every_unsupported_counter();
    return test_finish();
}
