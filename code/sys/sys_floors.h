// SPDX-License-Identifier: GPL-3.0-or-later
// The harness frame time floors: a checked in ceiling per scenario for the startup window and the
// steady state. A run that goes above a ceiling fails frame_timing_test. Ceilings only move down:
// lower one when a run proves a better number, never raise one to hide a regression. Pure data and
// comparisons, nothing here touches a device.
#pragma once
#include "sys_frame.h"
#include <cstdint>
#include <cstring>

namespace dfs::sys {

/** The highest frame times and counts a window of frames may reach and still pass. */
struct FloorCeilings {
    uint64_t worst_frame_ns, p99_frame_ns, hitches, underruns;
};

/** The ceilings of one named scenario for its startup window and its steady state. */
struct ScenarioFloors {
    const char *scenario;
    FloorCeilings startup, steady;
};

/** Bits that mark which ceilings a measured run broke. */
enum FloorBreach : uint32_t {
    kBreachWorstFrame = 1,
    kBreachP99Frame = 2,
    kBreachHitches = 4,
    kBreachUnderruns = 8,
};

inline constexpr uint64_t kMs = 1'000'000;

// boot_realtime is the disc boot with windowless video and dummy audio. The two synthetic scenarios
// drive the fake clock of frame_timing_test, so their ceilings sit just over the modelled wake
// jitter and present cost.
inline constexpr ScenarioFloors kHarnessFloors[] = {
    {"boot_realtime", {40 * kMs, 20 * kMs, 20, 10}, {40 * kMs, 20 * kMs, 20, 10}},
    {"synthetic_cap60", {22 * kMs, 22 * kMs, 0, 0}, {22 * kMs, 22 * kMs, 0, 0}},
    {"synthetic_stall250", {300 * kMs, 22 * kMs, 2, 0}, {22 * kMs, 22 * kMs, 0, 0}},
};

/** Looks up the ceilings of a scenario by name, or null when the table holds none. */
inline const ScenarioFloors *find_floors(const char *scenario) {
    for (const auto &f : kHarnessFloors) {
        if (!std::strcmp(f.scenario, scenario)) {
            return &f;
        }
    }
    return nullptr;
}

/** Names the ceilings a measured window breaks as FloorBreach bits, zero when every one holds. */
inline uint32_t check_floor(const FloorCeilings &ceiling, uint64_t worst_frame_ns,
                            uint64_t p99_frame_ns, uint64_t hitches, uint64_t underruns) {
    const uint32_t worst = worst_frame_ns > ceiling.worst_frame_ns ? kBreachWorstFrame : 0u;
    const uint32_t p99 = p99_frame_ns > ceiling.p99_frame_ns ? kBreachP99Frame : 0u;
    const uint32_t hitched = hitches > ceiling.hitches ? kBreachHitches : 0u;
    const uint32_t underran = underruns > ceiling.underruns ? kBreachUnderruns : 0u;
    return worst | p99 | hitched | underran;
}
/** Checks a telemetry window against a ceiling, taking its worst interval, p99 and hitches. */
inline uint32_t check_floor(const FloorCeilings &ceiling, const FrameTelemetry::Window &window,
                            uint64_t underruns) {
    return check_floor(ceiling, window.interval.max, window.interval.p99, window.hitches,
                       underruns);
}

/** True when next never sits above old in any ceiling, the only way a ceiling may change. */
inline bool ceilings_only_move_down(const FloorCeilings &old, const FloorCeilings &next) {
    const bool frames =
        next.worst_frame_ns <= old.worst_frame_ns && next.p99_frame_ns <= old.p99_frame_ns;
    return frames && next.hitches <= old.hitches && next.underruns <= old.underruns;
}
} // namespace dfs::sys
