// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_telemetry.h"
#include "sys_diagnostics.h"
#include "sys_public.h"
#include "sys_report.h"
#include <array>
#include <cstdio>
#include <stdexcept>
#if MOTECH_PROFILE
#include <ctime>
#include <system_error>
#include <unistd.h>
#include <utility>
extern "C" {
#include <motech_profiler.h>
}
#endif

namespace dfs::sys {
namespace {
constexpr double kNsPerMillisecondF = 1e6;
constexpr double kNsPerSecondF = 1e9;
constexpr double kPercent = 100.0;
/** Room for one formatted line of the report. */
constexpr size_t kLineBytes = 4096;

/** Converts nanoseconds to milliseconds. */
double to_ms(uint64_t ns) {
    return double(ns) / kNsPerMillisecondF;
}

/** Casts a counter for printing with the unsigned long long conversion. */
unsigned long long wide(uint64_t value) {
    return static_cast<unsigned long long>(value);
}

/** Appends the first length characters of a formatted line to text, and fails when the line was cut
 *  or did not format. */
void append_formatted(std::string &text, const std::array<char, kLineBytes> &line, int length) {
    if (length < 0 || static_cast<size_t>(length) >= line.size()) {
        throw std::logic_error("A telemetry line did not fit its buffer");
    }
    text.append(line.data(), static_cast<size_t>(length));
}

/** Appends the raster busy, field interval and burst line of one window. */
void append_window(std::string &text, const char *name, const FrameTelemetry::Window &w,
                   uint64_t period_ns) {
    const double period = double(period_ns);
    std::array<char, kLineBytes> line{};
    const int length = std::snprintf(
        line.data(), line.size(),
        "window=%s fields=%zu raster_busy_ms p50=%.3f p99=%.3f max=%.3f "
        "raster_busy_p99_percent=%.1f field_interval_ms p50=%.3f p99=%.3f max=%.3f "
        "field_interval_p99_periods=%.3f hitches=%llu bursts=%llu\n",
        name, w.fields, to_ms(w.gs.p50), to_ms(w.gs.p99), to_ms(w.gs.max),
        double(w.gs.p99) * kPercent / period, to_ms(w.interval.p50), to_ms(w.interval.p99),
        to_ms(w.interval.max), double(w.interval.p99) / period, wide(w.hitches), wide(w.bursts));
    append_formatted(text, line, length);
}
} // namespace

std::string telemetry_report_text(const FrameTelemetry &telemetry, uint64_t period_ns) {
    if (period_ns == 0) {
        throw std::invalid_argument("The telemetry field period is zero");
    }
    if (telemetry.fields() == 0) {
        throw std::logic_error("The telemetry run recorded no field");
    }
    std::string text;
    std::array<char, kLineBytes> head{};
    const int length = std::snprintf(
        head.data(), head.size(), "telemetry report period_ns=%llu rate_hz=%.2f fields=%zu\n",
        wide(period_ns), kNsPerSecondF / double(period_ns), telemetry.fields());
    append_formatted(text, head, length);
    append_window(text, "startup", telemetry.startup(), period_ns);
    append_window(text, "steady", telemetry.steady(), period_ns);
    return text;
}

std::filesystem::path telemetry_path(const std::filesystem::path &user_dir) {
    if (user_dir.empty()) {
        throw std::invalid_argument("The host has no user folder for the telemetry file");
    }
    return user_dir / kTelemetryFileName;
}

bool write_telemetry_report(const FrameTelemetry &telemetry, uint64_t period_ns,
                            const std::filesystem::path &user_dir) {
    const std::filesystem::path path = telemetry_path(user_dir);
    return write_atomic(path, telemetry_report_text(telemetry, period_ns));
}

bool write_telemetry_if_enabled(const FrameTelemetry &telemetry, uint64_t period_ns,
                                const std::filesystem::path &user_dir) {
    if (diagnostics().telemetry_fields == 0) {
        return false;
    }
    return write_telemetry_report(telemetry, period_ns, user_dir);
}

#if MOTECH_PROFILE
namespace {
/** Threads that mark at once: the guest, the raster, the presenter, the audio and the drivers. */
constexpr uint32_t kProfileThreads = 32;
/** Zones one thread holds until the writer takes them. */
constexpr uint32_t kProfileSpans = 1u << 14;
/** Live heap blocks the audit holds. */
constexpr uint32_t kProfileBlocks = 1u << 20;
/** The first field of the trace, once a match runs, and its length. */
constexpr uint64_t kProfileTraceFirst = 1800;
constexpr uint64_t kProfileTraceFields = 120;

/** The running profile, or null. */
MoTechProfiler *g_profiler = nullptr;

/** Makes the folder of this run. The time and the process keep two runs apart. */
std::filesystem::path make_profile_folder(const std::filesystem::path &user_dir) {
    if (user_dir.empty()) {
        throw std::runtime_error("The host has no user folder for the profile");
    }
    auto folder = user_dir / (kProfileFolderName + std::to_string(std::time(nullptr)) + "-" +
                              std::to_string(getpid()));
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) {
        throw std::runtime_error("Cannot make the profile folder " + folder.string());
    }
    return folder;
}

/** Finds the function map that the build wrote beside the program, or an empty path. */
std::filesystem::path find_function_map() {
    std::error_code error;
    auto map = std::filesystem::read_symlink("/proc/self/exe", error);
    map += ".map";
    if (error || !std::filesystem::is_regular_file(map, error)) {
        dfs_write_text(stderr, "profile: no function map %s, so no function is timed\n",
                       map.c_str());
        return {};
    }
    return map;
}
} // namespace

ProfileSession::ProfileSession(const std::filesystem::path &user_dir, const std::string &commit,
                               uint64_t budget_ns)
    : folder_(make_profile_folder(user_dir)) {
    const auto map = find_function_map();
    const MoTechProfilerConfig config = {.table = MOTECH_TABLE_HEADER(MoTechProfilerConfig),
                                         .product = "dutyfree2000",
                                         .commit = commit.c_str(),
                                         .out_dir = folder_.c_str(),
                                         .function_map = map.empty() ? nullptr : map.c_str(),
                                         .budget_ns = budget_ns,
                                         .verbosity = MOTECH_PROFILER_NORMAL,
                                         .threads = kProfileThreads,
                                         .spans = kProfileSpans,
                                         .allocations = kProfileBlocks,
                                         .trace_first = kProfileTraceFirst,
                                         .trace_frames = kProfileTraceFields};
    MoTechProfiler *profiler = nullptr;
    int status = motech_profiler_create(&config, &profiler);
    if (status == MOTECH_OK) {
        status = motech_profile_bind(motech_profiler_api(profiler));
        if (status != MOTECH_OK) {
            (void)motech_profiler_close(profiler);
        }
    }
    if (status != MOTECH_OK) {
        throw std::runtime_error(std::string("Cannot start the profiler: ") +
                                 motech_status_name(status));
    }
    g_profiler = profiler;
    dfs_write_text(stderr, "profile: writing %s\n", folder_.c_str());
}

ProfileSession::~ProfileSession() {
    (void)close_profile();
}

bool close_profile() {
    MoTechProfiler *const profiler = std::exchange(g_profiler, nullptr);
    if (!profiler) {
        return true;
    }
    int status = motech_profile_unbind(motech_profiler_api(profiler));
    const int closed = motech_profiler_close(profiler);
    status = status == MOTECH_OK ? closed : status;
    dfs_write_text(stderr, "profile: closed, %s\n", motech_status_name(status));
    return status == MOTECH_OK;
}
#endif
} // namespace dfs::sys
