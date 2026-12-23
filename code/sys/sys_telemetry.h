// SPDX-License-Identifier: GPL-3.0-or-later
/** The telemetry report file: raster busy time, the field interval p99 and the catch up bursts of a
 *  run, written to telemetry.txt in the user folder when the diagnostics ask for it. The desktop
 *  and the Android build share this code, and the Android activity hands the preferences folder
 *  over the same way the desktop finds it. */
#pragma once
#include "sys_frame.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace dfs::sys {
/** The name of the report file inside the user folder. */
inline constexpr const char *kTelemetryFileName = "telemetry.txt";

/** Renders the report of a run as text. The field period is the one the run held, in nanoseconds,
 *  so any dynamic rate reports its own busy share and interval ratio. Throws std::invalid_argument
 *  on a zero period and std::logic_error when the run recorded no field. */
std::string telemetry_report_text(const FrameTelemetry &telemetry, uint64_t period_ns);

/** Names the report file inside the user folder. Throws std::invalid_argument on an empty folder,
 *  since the host then has nowhere to write. */
std::filesystem::path telemetry_path(const std::filesystem::path &user_dir);

/** Writes the report into the user folder, replacing any older one whole. Returns false when the
 *  write failed. Throws like telemetry_report_text and telemetry_path. */
[[nodiscard]] bool write_telemetry_report(const FrameTelemetry &telemetry, uint64_t period_ns,
                                          const std::filesystem::path &user_dir);

/** Writes the report into the user folder when the loaded diagnostics set telemetry fields. Returns
 *  true when a file was written and false when the option is off or the write failed. */
[[nodiscard]] bool write_telemetry_if_enabled(const FrameTelemetry &telemetry, uint64_t period_ns,
                                              const std::filesystem::path &user_dir);
} // namespace dfs::sys
