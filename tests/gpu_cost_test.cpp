// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU cost harness. It boots the disc on the real binary in a GL window, lets the title screen
// run for 1800 fields at the guest rate, and holds the cost of the GPU path to its bar: the GPU
// time of a field under 4 ms at the 99th percentile, the field interval within 1.2 field periods,
// and no blend, alias or texture the GPU path had to skip. Every other unsupported counter is
// printed for the record. A run with no disc is reported as skipped. The disc is extracted once
// into the shared data folder, and a run that passes removes its run folder.
#include "audio_fake.h"
#include "disc_extract.h"
#include "fakes/report_reader.h"
#include "sys/sys_time.h"
#include "ui/options_store.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>

using namespace dfs;

namespace {
/** The status ctest reads as a skipped test. */
constexpr int kSkipStatus = 77;
/** The seconds a disc run may take before it is killed, so a hung run frees its slot. */
constexpr int kRunBoundSeconds = 900;
/** The length of the title screen run in fields. */
constexpr size_t kTitleFields = 1800;
/** The bar of the GPU time of one field at the 99th percentile, in milliseconds. */
constexpr double kGpuP99BudgetMs = 4.0;
/** The field interval bar at the 99th percentile, as a share of the field period. */
constexpr double kIntervalP99Periods = 1.2;
/** The slowest field rate that still counts as the guest rate. */
constexpr double kMinFieldRateHz = 55.0;
/** Nanoseconds in a microsecond, for the interval the frames line reports. */
constexpr double kNsPerMicrosecond = 1000.0;
/** The counters that must read zero, and the ones the run prints for the record. */
constexpr const char *kZeroCounters[] = {"unsupported_blend", "unsupported_alias",
                                         "unsupported_texture"};
constexpr const char *kRecordedCounters[] = {"unsupported_mask", "unsupported_date",
                                             "unsupported_pabe", "unsupported_colclamp"};

/** The numbers of the frames line the run prints. */
struct Frames {
    bool found = false;
    size_t count = 0;
    double rate_hz = 0;
    unsigned long long interval_p99_us = 0;
};

/** Writes the config.cfg the real binary reads from its scratch preferences directory. The run
 *  is realtime with a window, and the telemetry report ends it after the given fields. */
void write_scratch_settings(const std::filesystem::path &scratch, size_t fields) {
    TsOptions options;
    options.diag_realtime = 1;
    options.diag_headless = 0;
    options.diag_telemetry_fields = int(fields);
    OptionsStore store(std::make_shared<dfs::Engine>(scratch / "xdg/TimeSplitters/Recomp/user"),
                       fake_audio());
    assert(store.request(options).empty());
}

/** Reads the interval p99 and the rate out of a frames line. */
Frames parse_frames(const char *line) {
    Frames f;
    unsigned long long p50 = 0, p95 = 0, max = 0, spikes = 0;
    double jitter = 0;
    unsigned long long work[4] = {};
    f.found = std::sscanf(line,
                          "frames: vblank n=%zu rate_hz=%lf interval_us p50=%llu p95=%llu "
                          "p99=%llu max=%llu spikes=%llu jitter=%lf work_us p50=%llu p95=%llu "
                          "p99=%llu max=%llu",
                          &f.count, &f.rate_hz, &p50, &p95, &f.interval_p99_us, &max, &spikes,
                          &jitter, &work[0], &work[1], &work[2], &work[3]) == 12;
    return f;
}

/** What the run printed that the bar reads. */
struct Run {
    std::string output;
    Frames frames;
    test::GpuP99 gpu;
    int status = -1;
};

/** Runs the binary under the run folder on the shared disc data and keeps what it printed. */
Run run_title(const char *exe, const std::filesystem::path &data,
              const std::filesystem::path &scratch) {
    const std::string command =
        test::disc_run_command({scratch, data, exe, "", test::host_data_dirs(), kRunBoundSeconds});
    std::filesystem::create_directories(scratch / "home");
    Run run;
    FILE *pipe = popen(command.c_str(), "r");
    assert(pipe);
    char line[4096];
    while (std::fgets(line, sizeof line, pipe)) {
        std::fputs(line, stdout);
        run.output += line;
        if (!std::strncmp(line, "frames:", 7)) {
            run.frames = parse_frames(line);
        }
        if (!std::strncmp(line, "telemetry:", 10) && std::strstr(line, "window=steady ")) {
            run.gpu = test::parse_gpu_p99(line);
        }
    }
    run.status = pclose(pipe);
    return run;
}

/** Holds the run to the bar and prints the counters for the record. */
bool check_bar(const Run &run) {
    bool ok = WIFEXITED(run.status) && WEXITSTATUS(run.status) == 0 && run.frames.found;
    ok = ok && run.frames.count >= kTitleFields && run.frames.rate_hz > kMinFieldRateHz;
    const double period_us = double(sys::kNtscFieldNs) / kNsPerMicrosecond;
    ok = ok && double(run.frames.interval_p99_us) <= period_us * kIntervalP99Periods;
    ok = ok && run.gpu.reading == test::GpuReading::Value && run.gpu.ms < kGpuP99BudgetMs;
    std::printf("gpu cost: gpu p99 %.3f ms, field interval p99 %llu us of %.0f us\n", run.gpu.ms,
                run.frames.interval_p99_us, period_us);
    for (const char *name : kZeroCounters) {
        uint64_t value = 1;
        const bool named = test::parse_counter(run.output.c_str(), name, value);
        std::printf("gpu cost: %s %llu\n", name, static_cast<unsigned long long>(value));
        ok = ok && named && value == 0;
    }
    for (const char *name : kRecordedCounters) {
        uint64_t value = 0;
        const bool named = test::parse_counter(run.output.c_str(), name, value);
        std::printf("gpu cost: %s %llu%s\n", name, static_cast<unsigned long long>(value),
                    named ? "" : " (not printed)");
    }
    return ok;
}
} // namespace

/** Runs the title screen on the real binary and fails when any bar is missed. */
int main(int argc, char **argv) {
    const char *disc = std::getenv("DF_DISC_PATH");
    const char *scratch = std::getenv("DF_SCRATCH_DIR");
    if (argc < 2 || !disc || !scratch || !std::filesystem::is_regular_file(disc)) {
        std::printf("gpu cost skipped: pass the binary and set DF_DISC_PATH and DF_SCRATCH_DIR\n");
        return kSkipStatus;
    }
    const std::filesystem::path root = test::scratch_root(scratch);
    const std::filesystem::path data = test::disc_data(root, disc);
    const test::RunDir folder(root / test::kRunsFolder, "gpu-cost");
    write_scratch_settings(folder.path(), kTitleFields);
    const Run run = run_title(argv[1], data, folder.path());
    if (!check_bar(run) || test::holds_disc_data(folder.path())) {
        std::fprintf(stderr, "gpu cost: the bar was missed\n");
        return 1;
    }
    folder.pass();
    std::printf("gpu cost ok\n");
    return 0;
}
