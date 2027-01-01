// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_telemetry.h"
#include "sys_diagnostics.h"
#include "sys_disk.h"
#include "sys_public.h"
#include "sys_report.h"
#include <array>
#include <cstdio>
#include <stdexcept>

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
} // namespace dfs::sys
