// SPDX-License-Identifier: GPL-3.0-or-later
// Frame timing: the display cap never changes the simulation rate, presents stay smooth, spikes are
// caught, and a real realtime boot of a dump keeps its frame time inside bounds when one is given.
#include "audio_fake.h"
#include "fakes/fake_gpu.h"
#include "fakes/report_reader.h"
#include "fakes/scratch_folder.h"
#include "renderer/r_public.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_floors.h"
#include "sys/sys_frame.h"
#include "sys/sys_presenter.h"
#include "sys/sys_telemetry.h"
#include "sys/sys_time.h"
#include "ui/options_store.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#ifdef DF_DISC_RUNNER
#include "disc_extract.h"
#include <sys/wait.h>
#endif

using dfs::sys::frame_stats;
using dfs::sys::FrameStats;
using dfs::sys::VblankClock;

namespace {
#if defined(__SANITIZE_ADDRESS__)
constexpr bool kSanitized = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif
#else
constexpr bool kSanitized = false;
#endif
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
    std::vector<uint64_t> present_gaps, vblank_gaps, vblank_at;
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
        if (owed)
            run.vblank_at.push_back(now);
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
    assert(clock.next() == 1000 + dfs::sys::tick_start_ns(3, false));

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
    // Host work the clock skipped, such as opening the window, leaves neither the interval nor the
    // present cost, and a skip larger than either only empties it.
    dfs::sys::FrameTelemetry skipped(kVblank, 2);
    skipped.field({kSecond, 0, 0, 0, 0, 1});
    skipped.field({kSecond + kVblank + 200 * ms, 2 * ms, 205 * ms, 0, 0, 1, 0, 200 * ms});
    skipped.field({kSecond + 2 * kVblank + 200 * ms, 2 * ms, 3 * ms, 0, 0, 1, 0, 500 * ms});
    assert(skipped.startup().interval.max == kVblank);
    assert(skipped.startup().host.max == 5 * ms);
    assert(skipped.startup().hitches == 0);
    assert(skipped.steady().interval.max == 0 && skipped.steady().host.max == 0);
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

// A run of four fields at one field period, two in the startup window. The first startup field
// spends a quarter of the period rasterizing, the second owes two fields and takes two periods.
dfs::sys::FrameTelemetry run_at_period(uint64_t period) {
    dfs::sys::FrameTelemetry t(period, 2);
    uint64_t at = kSecond;
    t.field({at, 0, 0, 0, 0, 1});
    at += period;
    t.field({at, period / 4, 0, 0, 0, 1});
    at += 2 * period;
    t.field({at, period / 4, 0, 0, 0, 2});
    at += period;
    t.field({at, period / 8, 0, 0, 0, 1});
    at += period;
    t.field({at, period / 8, 0, 0, 0, 1});
    return t;
}

// Counts the lines of a report that hold a given text.
int lines_with(const std::string &text, const char *needle) {
    int count = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
        ++count;
    return count;
}

// The telemetry report holds raster busy, the field interval p99 and the bursts, whatever dynamic
// rate the run held, and it fails fast when it has nothing true to say.
void telemetry_report() {
    using dfs::sys::telemetry_report_text;
    constexpr uint64_t kOddRates[] = {984, 37, 60};
    for (const uint64_t rate : kOddRates) {
        const uint64_t period = kSecond / rate;
        const std::string text = telemetry_report_text(run_at_period(period), period);
        char rate_text[48];
        std::snprintf(rate_text, sizeof rate_text, "period_ns=%llu rate_hz=%.2f fields=4",
                      static_cast<unsigned long long>(period), double(kSecond) / double(period));
        assert(text.find(rate_text) != std::string::npos);
        assert(lines_with(text, "window=startup fields=2") == 1);
        assert(lines_with(text, "window=steady fields=2") == 1);
        // Startup: the busiest field raster took a quarter of the period, one field owed a burst.
        assert(text.find("raster_busy_p99_percent=25.0") != std::string::npos);
        assert(text.find("field_interval_p99_periods=2.000 hitches=1 bursts=1") !=
               std::string::npos);
        // Steady: a clean run at one period with an eighth of it rasterizing.
        assert(text.find("raster_busy_p99_percent=12.5") != std::string::npos);
        assert(text.find("field_interval_p99_periods=1.000 hitches=0 bursts=0") !=
               std::string::npos);
    }
    // Nothing true to say is an error, never an empty or guessed report.
    bool threw_zero_period = false, threw_empty_run = false, threw_empty_dir = false;
    try {
        (void)telemetry_report_text(run_at_period(kVblank), 0);
    } catch (const std::invalid_argument &) {
        threw_zero_period = true;
    }
    try {
        (void)telemetry_report_text(dfs::sys::FrameTelemetry(kVblank), kVblank);
    } catch (const std::logic_error &) {
        threw_empty_run = true;
    }
    try {
        (void)dfs::sys::telemetry_path({});
    } catch (const std::invalid_argument &) {
        threw_empty_dir = true;
    }
    assert(threw_zero_period && threw_empty_run && threw_empty_dir);
}

// The report lands whole in telemetry.txt of the user folder when the option is on, and nothing is
// written when it is off.
void telemetry_file() {
    namespace fs = std::filesystem;
    const dfs::test::ScratchFolder scratch("df-telemetry");
    const fs::path &dir = scratch.path();
    const dfs::sys::FrameTelemetry run = run_at_period(kVblank);
    assert(dfs::sys::write_telemetry_report(run, kVblank, dir));
    const fs::path file = dir / "telemetry.txt";
    assert(dfs::sys::telemetry_path(dir) == file);
    const std::string written = dfs::test::read_file(file);
    assert(written == dfs::sys::telemetry_report_text(run, kVblank));
    fs::remove(file);
    dfs::sys::Diagnostics off;
    dfs::sys::set_diagnostics(off);
    assert(!dfs::sys::write_telemetry_if_enabled(run, kVblank, dir));
    assert(!fs::exists(file));
}

// Reads back the line of the steady window that a telemetry report wrote.
std::string steady_line(const dfs::sys::FrameTelemetry &t) {
    std::FILE *sink = std::tmpfile();
    assert(sink);
    t.report(sink);
    std::rewind(sink);
    char line[1024];
    std::string found;
    while (std::fgets(line, sizeof line, sink))
        if (std::strstr(line, "window=steady"))
            found = line;
    std::fclose(sink);
    return found;
}

// The GPU time of a field rides in its cost. The report holds its 99th percentile when the device
// has a timer and says the time is unavailable when it has none, never a zero.
void gpu_time() {
    constexpr uint64_t kFields = 100;
    constexpr uint64_t kTypicalNs = 1'000'000, kSlowNs = 3'000'000;
    dfs::sys::FrameTelemetry timed(kVblank, 1), untimed(kVblank, 1);
    for (dfs::sys::FrameTelemetry *t : {&timed, &untimed}) {
        t->field({kSecond, 0, 0, 0, 0, 1});
        for (uint64_t i = 1; i <= kFields; ++i) {
            dfs::sys::FieldCost cost;
            cost.at_ns = kSecond + i * kVblank;
            cost.gpu_ns = i == kFields ? kSlowNs : kTypicalNs;
            cost.gpu_timer = t == &timed;
            t->field(cost);
        }
    }
    const dfs::test::GpuP99 with_timer = dfs::test::parse_gpu_p99(steady_line(timed).c_str());
    assert(with_timer.reading == dfs::test::GpuReading::Value);
    assert(std::fabs(with_timer.ms - double(kSlowNs) / 1e6) < 1e-3);
    const dfs::test::GpuP99 without = dfs::test::parse_gpu_p99(steady_line(untimed).c_str());
    assert(without.reading == dfs::test::GpuReading::Unavailable);
}

// The present line of a ring, as its report prints it.
std::string ring_line(const dfs::sys::FrameRing &ring) {
    std::FILE *sink = std::tmpfile();
    assert(sink);
    ring.report(sink);
    std::rewind(sink);
    char line[1024];
    assert(std::fgets(line, sizeof line, sink));
    std::fclose(sink);
    return line;
}

// A frame or field without a GPU time says unavailable, never zero, and stays out of the
// percentiles of those that have one, at a 984 Hz and at a 37 Hz cadence.
void gpu_time_log() {
    using namespace dfs::sys;
    FrameRecord record;
    assert(present_spike_line(record, 1).find(" gpu_ms=unavailable ") != std::string::npos);
    record.gpu_ns = 1'000;
    assert(present_spike_line(record, 1).find(" gpu_ms=0.001 ") != std::string::npos);
    record.gpu_ns = 3'500'000;
    assert(present_spike_line(record, 1).find(" gpu_ms=3.500 ") != std::string::npos);

    for (const uint64_t rate : {uint64_t(984), uint64_t(37)}) {
        const uint64_t period = kSecond / rate;
        for (const uint64_t gpu_ns : {uint64_t(1'000), uint64_t(3'500'000)}) {
            FrameRing ring;
            FrameTelemetry fields(period, 0);
            uint64_t at = kSecond;
            fields.field({at, 0, 0, 0, 0, 1});
            // Most frames have no sample, so zeros in their place would take over the median.
            for (int i = 0; i < 9; ++i) {
                FrameRecord frame;
                frame.at_ns = at += period;
                FieldCost cost;
                cost.at_ns = at;
                if (i >= 6) {
                    frame.gpu_ns = cost.gpu_ns = gpu_ns;
                    cost.gpu_timer = true;
                }
                ring.push(frame);
                fields.field(cost);
            }
            const dfs::test::GpuP99 held = dfs::test::parse_gpu_p99(ring_line(ring).c_str());
            assert(held.reading == dfs::test::GpuReading::Value);
            assert(std::fabs(held.ms - double(gpu_ns) / 1e6) < 1e-9);
            const FrameTelemetry::Window window = fields.steady();
            assert(window.gpu_timer && window.gpu.p50 == gpu_ns && window.gpu.max == gpu_ns);
        }
    }
    FrameRing untimed;
    untimed.push({kSecond});
    assert(dfs::test::parse_gpu_p99(ring_line(untimed).c_str()).reading ==
           dfs::test::GpuReading::Unavailable);
}

/** The GPU time the fake device of the presenter reports, none while zero. */
std::atomic<uint64_t> g_fake_gpu_ns{0};

// A fake GPU whose timer the test sets.
class TimedDevice final : public dfs::sys::PresentDevice {
  public:
    TimedDevice() : api_(fake_.api()) {
        api_.gpu_time = [](void *, uint64_t *ns) -> int {
            *ns = g_fake_gpu_ns.load();
            return *ns ? MOTECH_OK : MOTECH_ERR_NOT_FOUND;
        };
    }
    const MoTechGpuApi &api() override {
        return api_;
    }
    void finish() override {}

  private:
    dfs::test::FakeGpu fake_;
    MoTechGpuApi api_;
};

// The presenter thread records a missing sample as none, and a sample as it is.
void presenter_gpu_time() {
    using namespace dfs::sys;
    PresenterThread thread([] { return std::make_unique<TimedDevice>(); });
    const OverlayFrame overlay{};
    constexpr uint64_t kSamples[] = {0, 1'000, 3'500'000};
    size_t shown = 0;
    for (const uint64_t ns : kSamples) {
        g_fake_gpu_ns = ns;
        thread.submit({}, {64, 48}, {}, &overlay);
        // A second call only runs after the show that came with or before the first.
        thread.call([] {});
        thread.call([] {});
        const FrameRing frames = thread.frames();
        assert(frames.size() == ++shown);
        const std::optional<uint64_t> expected = ns ? std::optional(ns) : std::nullopt;
        assert(frames.at(shown - 1).gpu_ns == expected && thread.gpu_ns() == expected);
    }
}

// The timing ring marks an interval past 25 ms, keeps the newest records and holds them in place,
// so recording never allocates.
void timing_ring() {
    using namespace dfs::sys;
    static_assert(std::is_trivially_copyable_v<FrameRing>);
    constexpr uint64_t kShort = 1'000'000'000 / 984, kSlow = 1'000'000'000 / 37; // 984 Hz and 37 Hz
    FrameRing ring;
    uint64_t at = kSecond;
    assert(!ring.push({at}) && ring.at(0).interval_ns == 0);
    assert(!ring.push({at += kShort}));
    assert(!ring.push({at += kSpikeIntervalNs}));
    assert(ring.push({at += kSpikeIntervalNs + 1}));
    assert(ring.push({at += kSlow}) && ring.at(4).interval_ns == kSlow);
    assert(ring.size() == 5 && ring.frames() == 5 && ring.spikes() == 2);
    for (size_t i = 0; i < kFrameRingSize; ++i)
        assert(!ring.push({at += kShort, 0, 0, std::nullopt, uint32_t(i)}));
    assert(ring.size() == kFrameRingSize && ring.frames() == kFrameRingSize + 5);
    assert(ring.at(0).draw_calls == 0 && ring.at(kFrameRingSize - 1).draw_calls == 511);
    assert(ring.spikes() == 2);
}

// The real window path without a display: the presenter thread holds the context, so a readback is
// served while this thread only waits, and VSync is set on that thread. A host without an offscreen
// GL driver says so. A sanitized build skips it, since the driver keeps memory past exit.
void desktop_presenter() {
#if defined(TS_WITH_SDL) && !defined(_WIN32)
    if (kSanitized) {
        std::printf("desktop presenter skipped under the sanitizer\n");
        return;
    }
    using namespace dfs::sys;
    (void)setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
    try {
        open_window({419, 1999});
    } catch (const std::runtime_error &e) {
        std::printf("desktop presenter skipped: %s\n", e.what());
        return;
    }
    constexpr uint32_t kName = 90001, kRed = 0xFF0000FFu;
    GpuList list;
    list.create_target(kName, {8, 8}, false);
    MoTechGpuPassCommand pass{};
    pass.color = kName;
    pass.clears_color = 1;
    pass.clear_color = kRed;
    list.pass(pass, {});
    gpu_enqueue(std::move(list));
    assert(gpu_readback(kName, {0, 0, 1, 1}) == std::vector<uint32_t>{kRed});
    GpuDisplay display;
    display.target = kName;
    display.source = {0, 0, 8, 8};
    for (int i = 0; i < 3; ++i) {
        const NativeInput input = presenter().present(display, {}, nullptr);
        assert(input.output.w > 0 && input.output.h > 0);
    }
    if (set_vsync(false))
        assert(!dfs::sys::display().vsync);
    std::printf("desktop presenter ok\n");
#endif
}

// One rational clock, no drift: every tick of 100000 starts exactly where floor(n * per / ticks)
// says, and a wall clock walked in uneven steps ends with exactly the ticks that time holds.
void tick_clock_zero_drift() {
    using namespace dfs::sys;
    constexpr uint64_t kTicks = 100000;
    for (bool pal : {false, true}) {
        const TickRate rate = tick_rate(pal);
        assert(rate == (pal ? kPalRate : kNtscRate));
        TickClock clock(rate, 2);
        const uint64_t origin = 5 * kSecond;
        assert(clock.advance(origin) == 0 && clock.next_ns() == origin + tick_start_ns(1, rate));
        for (uint64_t k = 1; k <= kTicks; ++k) {
            const uint64_t start = tick_start_ns(k, rate);
            // Exact floor: start * ticks <= k * per < (start + 1) * ticks, with no overflow here.
            assert(start * rate.ticks <= k * rate.per_ns &&
                   k * rate.per_ns < (start + 1) * rate.ticks);
            assert(clock.advance(origin + start - 1) == 0);
            assert(clock.advance(origin + start) == 1);
        }
        assert(clock.delivered() == kTicks && clock.dropped() == 0);
        assert(tick_start_ns(kTicks, rate) == (pal ? 2000000000000ull : 1668333333333ull));
        // The origin of the next hundred thousand is the same grid, so nothing was lost or gained.
        assert(tick_at(tick_start_ns(kTicks, rate), rate) == kTicks);
        assert(tick_at(tick_start_ns(kTicks, rate) - 1, rate) == kTicks - 1);
    }
    // Uneven wall steps under a tick give the same count as the grid holds, in one pass.
    for (bool pal : {false, true}) {
        const TickRate rate = tick_rate(pal);
        TickClock clock(rate, 2);
        uint32_t seed = 7;
        uint64_t at = 0, total = 0;
        clock.advance(at);
        const uint64_t end = tick_start_ns(kTicks, rate);
        while (at < end) {
            at = std::min(end, at + 1 + next_random(seed) % 9'000'000);
            total += clock.advance(at);
        }
        assert(total == kTicks && clock.delivered() == kTicks && clock.dropped() == 0);
    }
    // The generic rate of the legacy period constructor is one tick per period.
    VblankClock legacy(1'000'000, 2);
    legacy.due(0);
    assert(legacy.next() == 1'000'000 && legacy.due(1'000'000) == 1 && legacy.next() == 2'000'000);
}

// A host stall drops wall time past the catch up bound. The ticks handed out are whole, the grid
// keeps its phase, and the step is only ever told a count.
void tick_clock_stall() {
    using namespace dfs::sys;
    for (bool pal : {false, true}) {
        const TickRate rate = tick_rate(pal);
        TickClock clock(rate, 2);
        const uint64_t origin = 1000;
        clock.advance(origin);
        uint64_t stepped = 0; // the simulation step sees nothing but this count
        stepped += clock.advance(origin + tick_start_ns(1, rate));
        // A one hour stall owes 215784 NTSC ticks or 180000 PAL. Two are stepped.
        const uint64_t stalled = origin + 3600 * kSecond;
        const uint32_t run = clock.advance(stalled);
        stepped += run;
        assert(run == 2 && stepped == 3);
        assert(clock.delivered() == 3);
        const uint64_t reached = tick_at(stalled - origin, rate);
        assert(clock.dropped() == reached - 3);
        // The next tick is on the grid and no more than one tick away: the wall time was dropped,
        // no tick was stretched or shortened.
        const uint64_t next = clock.next_ns();
        assert(next > stalled && next - stalled <= (pal ? kPalFieldNs : kNtscFieldNs) + 1);
        assert(tick_start_ns(tick_at(next - origin, rate), rate) == next - origin);
        assert(clock.advance(next - 1) == 0);
        assert(clock.advance(next) == 1 && clock.delivered() == 4);
        // A stall under the bound loses nothing at all.
        TickClock small(rate, 3);
        small.advance(0);
        assert(small.advance(tick_start_ns(3, rate) + 5) == 3 && small.dropped() == 0);
        // Alpha after a stall still sits inside the tick: the last tick reached.
        const TickAlpha a = clock.alpha(next + 1);
        assert(a.rem == 1 && a.len > 1);
    }
    // Pausing moves the grid with the pause and loses nothing.
    TickClock paused(kNtscRate, 2);
    paused.advance(0);
    paused.skip(kSecond);
    assert(paused.advance(kSecond + tick_start_ns(1, false) - 1) == 0);
    assert(paused.advance(kSecond + tick_start_ns(1, false)) == 1);
    // Changing the rate re-anchors instead of mixing grids.
    paused.set_rate(kPalRate);
    assert(paused.next_ns() == 0 && paused.advance(7) == 0 && paused.next_ns() == 7 + kPalFieldNs);
}

// Alpha is the integer remainder over the tick length: zero at a start, strictly under one inside a
// tick, one only past the end, and it rebuilds the time exactly.
void tick_alpha_exact() {
    using namespace dfs::sys;
    for (bool pal : {false, true}) {
        const TickRate rate = tick_rate(pal);
        TickClock clock(rate, 2);
        const uint64_t origin = 123456789;
        clock.advance(origin);
        uint64_t checked = 0;
        for (uint64_t t = 0; t < 3 * kSecond; t += 7919) {
            clock.advance(origin + t);
            const TickAlpha a = clock.alpha(origin + t);
            const double v = a.value();
            assert(a.rem < a.len && v >= 0.0 && v < 1.0);
            assert(a.len == tick_start_ns(tick_at(t, rate) + 1, rate) -
                                tick_start_ns(tick_at(t, rate), rate));
            assert(tick_start_ns(tick_at(t, rate), rate) + a.rem == t);
            ++checked;
        }
        assert(checked > 100000);
        // Exactly zero on every tick start and one step under one just before the next.
        for (uint64_t k = 1; k < 600; ++k) {
            const uint64_t start = tick_start_ns(k, rate), next = tick_start_ns(k + 1, rate);
            TickClock edge(rate, 2);
            edge.advance(0);
            edge.advance(start);
            assert(edge.alpha(start).rem == 0 && edge.alpha(start).value() == 0.0);
            const TickAlpha last = edge.alpha(next - 1);
            assert(last.rem + 1 == last.len && last.value() < 1.0);
            // Not yet advanced past the end: the value is exactly one, never above.
            const TickAlpha past = edge.alpha(next + 12345);
            assert(past.rem == past.len && past.value() == 1.0);
        }
    }
    assert(TickClock(kNtscRate, 2).alpha(5).value() == 0.0);
}

// Telemetry of a driven run, scored against the checked in ceilings of its scenario.
dfs::sys::FrameTelemetry telemetry_of(const Run &run) {
    dfs::sys::FrameTelemetry t(kVblank);
    for (uint64_t at : run.vblank_at)
        t.field({at, 0, 0, 0, 0, 1});
    return t;
}

void floors() {
    using namespace dfs::sys;
    // Each ceiling is checked alone: at the ceiling holds, one over breaks only that bit.
    const FloorCeilings c{40 * kMs, 20 * kMs, 3, 2};
    assert(check_floor(c, 40 * kMs, 20 * kMs, 3, 2) == 0);
    assert(check_floor(c, 40 * kMs + 1, 20 * kMs, 3, 2) == kBreachWorstFrame);
    assert(check_floor(c, 40 * kMs, 20 * kMs + 1, 3, 2) == kBreachP99Frame);
    assert(check_floor(c, 40 * kMs, 20 * kMs, 4, 2) == kBreachHitches);
    assert(check_floor(c, 40 * kMs, 20 * kMs, 3, 3) == kBreachUnderruns);
    assert(check_floor(c, 99 * kMs, 99 * kMs, 9, 9) == 15);
    // Ceilings only move down.
    assert(ceilings_only_move_down(c, c));
    assert(ceilings_only_move_down(c, {39 * kMs, 20 * kMs, 3, 0}));
    assert(!ceilings_only_move_down(c, {41 * kMs, 20 * kMs, 3, 2}));
    assert(!ceilings_only_move_down(c, {40 * kMs, 21 * kMs, 3, 2}));
    assert(!ceilings_only_move_down(c, {40 * kMs, 20 * kMs, 4, 2}));
    assert(!ceilings_only_move_down(c, {40 * kMs, 20 * kMs, 3, 3}));
    // The table names each scenario, and no worst frame ceiling sits under its p99 ceiling.
    assert(find_floors("boot_realtime") && find_floors("synthetic_cap60") &&
           find_floors("synthetic_stall250") && !find_floors("nothing"));
    for (const auto &f : kHarnessFloors) {
        assert(f.startup.worst_frame_ns >= f.startup.p99_frame_ns);
        assert(f.steady.worst_frame_ns >= f.steady.p99_frame_ns);
        assert(f.startup.p99_frame_ns > 0 && f.steady.p99_frame_ns > 0);
    }
    // Synthetic runs hold their ceilings, and a tightened ceiling is caught.
    const struct {
        const char *name;
        Run run;
    } scenarios[] = {
        {"synthetic_cap60", drive(Hz60, 20 * kSecond)},
        {"synthetic_stall250", drive(Hz60, 20 * kSecond, 3 * kSecond, 250'000'000ull)}};
    for (const auto &s : scenarios) {
        const FrameTelemetry t = telemetry_of(s.run);
        const ScenarioFloors *f = find_floors(s.name);
        assert(f && t.startup().fields == 600 && t.steady().fields > 500);
        assert(check_floor(f->startup, t.startup(), 0) == 0);
        assert(check_floor(f->steady, t.steady(), 0) == 0);
        FloorCeilings tight = f->steady;
        tight.worst_frame_ns = t.steady().interval.max - 1;
        assert(check_floor(tight, t.steady(), 0) == kBreachWorstFrame);
        assert(check_floor(f->steady, t.steady(), 1) ==
               (f->steady.underruns ? 0u : kBreachUnderruns));
    }
    // The stall run really does break the no stall ceilings of the same window.
    const FrameTelemetry stalled = telemetry_of(scenarios[1].run);
    assert(check_floor(find_floors("synthetic_cap60")->startup, stalled.startup(), 0) ==
           (kBreachWorstFrame | kBreachHitches));
}

#ifdef DF_DISC_RUNNER
// The numbers of one telemetry line, in nanoseconds and counts.
struct Window {
    bool found = false;
    uint64_t worst_ns = 0, p99_ns = 0, hitches = 0;
    dfs::test::GpuP99 gpu;
};
Window parse_window(const char *line, const char *name) {
    Window w;
    const std::string tag = std::string("window=") + name + " ";
    const char *worst = std::strstr(line, "worst_frame_ms=");
    const char *p99 = std::strstr(line, " p99_frame_ms=");
    const char *hitches = std::strstr(line, " hitches=");
    if (!std::strstr(line, tag.c_str()) || !worst || !p99 || !hitches)
        return w;
    w.found = true;
    w.gpu = dfs::test::parse_gpu_p99(line);
    w.worst_ns = uint64_t(std::llround(std::strtod(worst + 15, nullptr) * 1e6));
    w.p99_ns = uint64_t(std::llround(std::strtod(p99 + 14, nullptr) * 1e6));
    w.hitches = std::strtoull(hitches + 9, nullptr, 10);
    return w;
}

// Writes the canonical config.cfg the real binary reads from its scratch preferences directory.
// The run is realtime and headless and the telemetry report ends it after the given fields.
// SDL keeps the preferences of the app under <data home>/TimeSplitters/Recomp.
void write_scratch_settings(const std::filesystem::path &scratch, size_t fields) {
    TsOptions options;
    options.diag_realtime = 1;
    options.diag_headless = 1;
    options.diag_telemetry_fields = static_cast<int>(fields);
    OptionsStore store(std::make_shared<dfs::Engine>(scratch / "xdg/TimeSplitters/Recomp/user"),
                       fake_audio());
    assert(store.request(options).empty());
}

// A real realtime boot of the dump, reporting its own frame times. Skipped with a message when no
// dump is given. DF_FRAMESTATS_FIELDS sets the run length in fields and DF_TELEMETRY_OUT appends
// the telemetry lines to a file for before and after comparisons. The run is configured only by
// the config.cfg written into the preferences directory of its run folder. The disc is extracted
// once into the shared data folder, and a run that passes removes its folder.
bool real_profile(const char *exe) {
    // A hung run is killed after this many seconds, so it frees its slot and the test fails.
    constexpr int kRunBoundSeconds = 900;
    const char *disc = std::getenv("DF_DISC_PATH");
    const char *scratch = std::getenv("DF_SCRATCH_DIR");
    if (!exe || !disc || !scratch || !std::filesystem::is_regular_file(disc)) {
        std::printf("real realtime profile skipped: set DF_DISC_PATH and DF_SCRATCH_DIR\n");
        return true;
    }
    const char *fields_env = std::getenv("DF_FRAMESTATS_FIELDS");
    const size_t fields =
        fields_env ? std::max<size_t>(1800, std::strtoull(fields_env, nullptr, 10)) : 1800;
    const std::filesystem::path root = dfs::test::scratch_root(scratch);
    const std::filesystem::path data = dfs::test::disc_data(root, disc);
    const dfs::test::RunDir run(root / dfs::test::kRunsFolder, "frame-timing");
    write_scratch_settings(run.path(), fields);
    const std::string command = dfs::test::disc_run_command(
        {run.path(), data, exe,
         "SDL_VIDEO_DRIVER=\"${SDL_VIDEO_DRIVER:-offscreen}\" SDL_AUDIO_DRIVER=dummy",
         dfs::test::host_data_dirs(), kRunBoundSeconds});
    const char *telemetry_out = std::getenv("DF_TELEMETRY_OUT");
    FILE *record = telemetry_out ? std::fopen(telemetry_out, "a") : nullptr;
    size_t telemetry_lines = 0;
    Window startup, steady;
    unsigned long long underruns = 0;
    std::filesystem::create_directories(run.path() / "home");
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
            if (const Window w = parse_window(line, "startup"); w.found)
                startup = w;
            if (const Window w = parse_window(line, "steady"); w.found)
                steady = w;
            if (const char *u = std::strstr(line, "telemetry: audio"))
                if (const char *n = std::strstr(u, " underruns="))
                    underruns = std::strtoull(n + 11, nullptr, 10);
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
    // The checked in floors for this scenario. The underrun count covers the whole run, so it is
    // held to the two windows' ceilings together.
    const dfs::sys::ScenarioFloors *limits = dfs::sys::find_floors("boot_realtime");
    assert(limits && startup.found && steady.found);
    // The headless run draws on the soft device, which has no timer, so both windows say so.
    assert(startup.gpu.reading == dfs::test::GpuReading::Unavailable);
    assert(steady.gpu.reading == dfs::test::GpuReading::Unavailable);
    const uint32_t startup_breach = dfs::sys::check_floor(limits->startup, startup.worst_ns,
                                                          startup.p99_ns, startup.hitches, 0);
    const uint32_t steady_breach =
        dfs::sys::check_floor(limits->steady, steady.worst_ns, steady.p99_ns, steady.hitches, 0);
    const bool underrun_breach = underruns > limits->startup.underruns + limits->steady.underruns;
    if (startup_breach || steady_breach || underrun_breach)
        std::printf("floor violation: startup=%u steady=%u underruns=%llu\n", startup_breach,
                    steady_breach, underruns);
    assert(!startup_breach && !steady_breach && !underrun_breach);
    // The game keeps its speed: the field rate stays near the 59.94 Hz clock, with no stall near a
    // second.
    assert(rate > 25.0 && rate < 61.0);
    assert(interval[3] < 1'000'000);
    assert(work[2] < 100'000);
    assert(!dfs::test::holds_disc_data(run.path()));
    run.pass();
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
    telemetry_report();
    telemetry_file();
    gpu_time();
    tick_clock_zero_drift();
    tick_clock_stall();
    tick_alpha_exact();
    floors();
#ifdef DF_DISC_RUNNER
    real_profile(argc > 1 ? argv[1] : nullptr);
#else
    (void)argc;
    (void)argv;
#endif
    timing_ring();
    gpu_time_log();
    presenter_gpu_time();
    desktop_presenter(); // last, since the window lives as long as the process
    std::printf("frame timing ok\n");
    return 0;
}
