// SPDX-License-Identifier: GPL-3.0-or-later
// Frame timing: the display cap never changes the simulation rate, presents stay smooth, spikes are
// caught, and a real realtime boot of a dump keeps its frame time inside bounds when one is given.
#include "renderer/r_public.h"
#include "sys/sys_frame.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

using dfs::sys::frame_stats;
using dfs::sys::FrameStats;
using dfs::sys::VblankClock;

namespace {
constexpr uint64_t kVblank = 16683333; // NTSC field period in the guest kernel.
constexpr uint64_t kSecond = 1'000'000'000ull;
constexpr uint64_t kWakeJitter = 2'000'000;  // a host wakes up to 2 ms late
constexpr uint64_t kPresentCost = 3'000'000; // an upload plus present may take 3 ms

enum Mode { Auto, Hz30, Hz60, Hz120, Unlocked };

TsOptions options_for(Mode mode) {
    TsOptions options;
    options.cap_policy = mode == Auto ? 0 : mode == Unlocked ? 2 : 1;
    options.cap_hz = mode == Hz30 ? 30 : mode == Hz60 ? 60 : 120;
    return options;
}

struct Run {
    uint64_t vblanks = 0, presents = 0, max_burst = 0;
    std::vector<uint64_t> present_gaps, vblank_gaps;
};

uint32_t next_random(uint32_t &state) {
    return state = state * 1664525u + 1013904223u;
}

// Drives the guest clock like the kernel: sleep to the deadline, wake late by a random amount, fire
// what is owed, and show a frame after the last one when the cap says it is due. The present costs
// host time.
Run drive(Mode mode, uint64_t duration_ns, uint64_t stall_at = 0, uint64_t stall_ns = 0) {
    VblankClock clock(kVblank, 2);
    dfs::renderer::FramePacer pacer;
    const TsOptions options = options_for(mode);
    Run run;
    uint32_t seed = 99;
    uint64_t now = kSecond, start = now, last_vblank = 0, last_present = 0;
    bool stalled = false;
    clock.due(now);
    while (now - start < duration_ns) {
        const uint32_t owed = clock.due(now);
        run.max_burst = std::max<uint64_t>(run.max_burst, owed);
        for (uint32_t i = 0; i < owed; ++i) {
            ++run.vblanks;
            if (last_vblank)
                run.vblank_gaps.push_back(now - last_vblank);
            last_vblank = now;
        }
        if (owed && pacer.due(now, options)) {
            ++run.presents;
            if (last_present)
                run.present_gaps.push_back(now - last_present);
            last_present = now;
            now += kPresentCost;
        }
        now = std::max(clock.next(), now + 1) + next_random(seed) % kWakeJitter;
        if (stall_ns && !stalled && now - start >= stall_at) {
            now += stall_ns;
            stalled = true;
        }
    }
    return run;
}

void tick_invariance() {
    const uint64_t seconds = 10;
    const uint64_t expected = seconds * kSecond / kVblank;
    for (Mode mode : {Auto, Hz30, Hz60, Hz120, Unlocked}) {
        const Run run = drive(mode, seconds * kSecond);
        // The same number of guest ticks in the same time at every cap, so physics speed does not
        // change.
        assert(run.vblanks + 3 >= expected && run.vblanks <= expected + 3);
        assert(run.max_burst <= 2);
    }
    // The guest clock does not know the cap at all, so the tick sequence is identical across caps.
    assert(drive(Hz30, 10 * kSecond).vblank_gaps == drive(Unlocked, 10 * kSecond).vblank_gaps);
}

void present_rates() {
    const double seconds = 10;
    const struct {
        Mode mode;
        double hz;
    } capped[] = {{Hz30, 30}, {Hz60, 59.94}};
    for (const auto &c : capped) {
        const Run run = drive(c.mode, uint64_t(seconds) * kSecond);
        assert(double(run.presents) >= c.hz * seconds * 0.97 &&
               double(run.presents) <= c.hz * seconds * 1.03);
    }
    // A cap above the guest field rate cannot show more fields than the guest makes, and never
    // fewer than 60.
    const Run fast = drive(Hz120, 10 * kSecond), open = drive(Unlocked, 10 * kSecond),
              automatic = drive(Auto, 10 * kSecond);
    assert(fast.presents == fast.vblanks && open.presents == open.vblanks &&
           automatic.presents == automatic.vblanks);
}

void smoothness() {
    for (Mode mode : {Hz60, Hz120, Unlocked, Auto}) {
        const Run run = drive(mode, 20 * kSecond);
        const FrameStats vblank = frame_stats(run.vblank_gaps);
        // Fields land on the field cadence within the wake jitter and the present cost, with no
        // bursts or long gaps.
        assert(vblank.max <= kVblank + kWakeJitter + kPresentCost + 1);
        assert(vblank.p99 <= kVblank + kWakeJitter + kPresentCost);
        assert(vblank.spikes == 0);
        assert(vblank.jitter_ns <= double(kWakeJitter + kPresentCost));
    }
    // A 30 Hz cap shows every other field on a steady cadence.
    const FrameStats half = frame_stats(drive(Hz30, 20 * kSecond).present_gaps);
    assert(half.p50 + kWakeJitter + kPresentCost >= 2 * kVblank &&
           half.p50 <= 2 * kVblank + kWakeJitter + kPresentCost);
    // A 30 Hz cap is exactly every other field, locked to the fields, so it never slips a field
    // however long it runs.
    assert(half.max <= 2 * kVblank + 2 * (kWakeJitter + kPresentCost));
    assert(half.spikes == 0);
    assert(frame_stats(drive(Hz30, 120 * kSecond).present_gaps).max <=
           2 * kVblank + 2 * (kWakeJitter + kPresentCost));
}

void spikes() {
    // A 250 ms host stall is one spike, limited to two catch up fields and never a runaway burst.
    const Run run = drive(Hz60, 10 * kSecond, 3 * kSecond, 250'000'000ull);
    const FrameStats stats = frame_stats(run.vblank_gaps);
    assert(stats.spikes >= 1 && stats.spikes <= 2);
    assert(stats.max >= 250'000'000ull);
    assert(run.max_burst <= 2);
    assert(frame_stats(drive(Hz60, 10 * kSecond).vblank_gaps).spikes == 0);

    // A late present inside the budget keeps the fixed rate: the schedule is wall clock, not after
    // the present.
    VblankClock clock(kVblank, 2);
    clock.due(1000);
    assert(clock.due(1000 + kVblank) == 1);
    assert(clock.due(1000 + 2 * kVblank + kVblank / 2) ==
           1); // 0.5 field late still on the original grid
    assert(clock.next() == 1000 + 3 * kVblank);

    std::vector<uint64_t> series(100, 16'000'000);
    series[99] = 80'000'000;
    const FrameStats known = frame_stats(series);
    assert(known.p50 == 16'000'000 && known.p95 == 16'000'000 && known.p99 == 80'000'000 &&
           known.spikes == 1);
    assert(frame_stats({}).max == 0);
}

// The telemetry splits each field interval into CPU and render time and keeps startup apart from
// the steady state.
void telemetry() {
    dfs::sys::FrameTelemetry t(kVblank, 3);
    uint64_t at = kSecond;
    t.field({at, 0, 0, 0, 0, 1}); // anchors only
    assert(t.fields() == 0);
    // Startup: three fields, one of them a 40 ms hitch with 25 ms of rasterizing that owed two
    // fields.
    const uint64_t ms = 1'000'000;
    at += kVblank;
    t.field({at, 4 * ms, 2 * ms, 1 * ms, 6 * ms, 1});
    at += 40 * ms;
    t.field({at, 25 * ms, 3 * ms, 1 * ms, 0, 2});
    at += kVblank;
    t.field({at, 4 * ms, 2 * ms, 1 * ms, 6 * ms, 1});
    // Steady: two fields that idle most of the period.
    at += kVblank;
    t.field({at, 3 * ms, 1 * ms, 1 * ms, 10 * ms, 1});
    at += kVblank;
    t.field({at, 3 * ms, 1 * ms, 1 * ms, 10 * ms, 1});
    assert(t.fields() == 5);
    const auto startup = t.startup(), steady = t.steady();
    assert(startup.fields == 3 && steady.fields == 2);
    assert(startup.render.max == 28 * ms);
    assert(startup.cpu.max == 12 * ms); // 40 less 28 render, no idle
    assert(startup.interval.max == 40 * ms);
    assert(startup.hitches == 1 && startup.bursts == 1);
    assert(steady.render.max == 4 * ms && steady.hitches == 0 && steady.bursts == 0);
    assert(steady.cpu.max == kVblank - 14 * ms);
    // Render splits into rasterizing, GS memory readout and the host present.
    assert(startup.gs.max == 25 * ms && startup.host.max == 3 * ms && startup.readout.max == 0);
    dfs::sys::FrameTelemetry split(kVblank, 1);
    split.field({kSecond, 0, 0, 0, 0, 1});
    split.field({kSecond + kVblank, 2 * ms, 5 * ms, 0, 0, 1, 3 * ms});
    split.field(
        {kSecond + 2 * kVblank, 2 * ms, 5 * ms, 0, 0, 1, 9 * ms}); // readout never above present
    assert(split.startup().readout.max == 3 * ms && split.startup().host.max == 2 * ms);
    assert(split.steady().readout.max == 5 * ms && split.steady().host.max == 0);
    // A boundary that does not move forward only re-anchors.
    t.field({at, 0, 0, 0, 0, 1});
    assert(t.fields() == 5);
    std::FILE *sink = std::tmpfile();
    assert(sink);
    t.report(sink);
    std::rewind(sink);
    char line[1024];
    assert(std::fgets(line, sizeof line, sink) &&
           std::strstr(line, "telemetry: window=startup fields=3 worst_cpu_ms=12.000"));
    assert(std::strstr(line, " gs_ms p50=4.000 p99=25.000 max=25.000 readout_ms p50=0.000"));
    assert(std::fgets(line, sizeof line, sink) &&
           std::strstr(line, "telemetry: window=steady fields=2"));
    std::fclose(sink);
}

#ifndef _WIN32
// A real realtime boot of the dump, windowless video, reporting its own frame times. Skipped with a
// message when no dump is given. DF_FRAMESTATS_FIELDS sets the run length in fields and
// DF_TELEMETRY_OUT appends the telemetry lines to a file for before and after comparisons.
bool real_profile(const char *exe) {
    const char *disc = std::getenv("DF_DISC_PATH");
    const char *scratch = std::getenv("DF_SCRATCH_DIR");
    if (!exe || !disc || !scratch || !std::filesystem::is_regular_file(disc)) {
        std::printf("real realtime profile skipped: set DF_DISC_PATH and DF_SCRATCH_DIR\n");
        return true;
    }
    const char *fields_env = std::getenv("DF_FRAMESTATS_FIELDS");
    const size_t fields =
        fields_env ? std::max<size_t>(1800, std::strtoull(fields_env, nullptr, 10)) : 1800;
    const std::string command =
        std::string("XDG_DATA_HOME=\"") + scratch + "/xdg\" HOME=\"" + scratch +
        "/home\" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy TS_FRAMESTATS=" +
        std::to_string(fields) + " \"" + exe + "\" --no-dialog --disc \"" + disc + "\" 2>&1";
    const char *telemetry_out = std::getenv("DF_TELEMETRY_OUT");
    FILE *record = telemetry_out ? std::fopen(telemetry_out, "a") : nullptr;
    size_t telemetry_lines = 0;
    std::filesystem::create_directories(std::filesystem::path(scratch) / "xdg");
    std::filesystem::create_directories(std::filesystem::path(scratch) / "home");
    FILE *pipe = popen(command.c_str(), "r");
    assert(pipe);
    char line[4096];
    unsigned long long interval[4] = {}, spikes = 0, work[4] = {};
    double jitter = 0, rate = 0;
    size_t frames = 0;
    bool found = false;
    while (std::fgets(line, sizeof line, pipe)) {
        if (!std::strncmp(line, "telemetry:", 10)) {
            std::fputs(line, stdout);
            if (record)
                std::fputs(line, record);
            ++telemetry_lines;
            continue;
        }
        if (std::strncmp(line, "frames:", 7))
            continue;
        std::fputs(line, stdout);
        if (record)
            std::fputs(line, record);
        found = std::sscanf(line,
                            "frames: vblank n=%zu rate_hz=%lf interval_us p50=%llu p95=%llu "
                            "p99=%llu max=%llu spikes=%llu "
                            "jitter=%lf work_us p50=%llu p95=%llu p99=%llu max=%llu",
                            &frames, &rate, &interval[0], &interval[1], &interval[2], &interval[3],
                            &spikes, &jitter, &work[0], &work[1], &work[2], &work[3]) == 12;
    }
    const int status = pclose(pipe);
    if (record)
        std::fclose(record);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0 && found && frames >= fields);
    assert(telemetry_lines >= 3);
    // The game keeps its speed: the field rate stays near the 59.94 Hz clock, with no stall near a
    // second.
    assert(rate > 25.0 && rate < 61.0);
    assert(interval[3] < 1'000'000);
    assert(work[2] < 100'000);
    return true;
}
#endif
} // namespace

int main(int argc, char **argv) {
    tick_invariance();
    present_rates();
    smoothness();
    spikes();
    telemetry();
#ifndef _WIN32
    real_profile(argc > 1 ? argv[1] : nullptr);
#else
    (void)argc;
    (void)argv;
#endif
    std::printf("frame timing ok\n");
    return 0;
}
