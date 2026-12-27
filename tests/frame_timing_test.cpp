// SPDX-License-Identifier: GPL-3.0-or-later
// Frame timing on fake clocks and a fake device: the display cap never changes the simulation rate,
// presents stay smooth, spikes are caught and the telemetry reports what a run held.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_gpu.h"
#include "fakes/report_reader.h"
#include "renderer/r_public.h"
#include "sys/sys_floors.h"
#include "sys/sys_frame.h"
#include "sys/sys_presenter.h"
#include "sys/sys_public.h"
#include "sys/sys_telemetry.h"
#include "sys/sys_time.h"
#include "ui/ui_options.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

using dfs::sys::frame_stats;
using dfs::sys::FrameStats;
using dfs::sys::VblankClock;

namespace {
/** The files the faked writer holds, by path. */
std::map<std::filesystem::path, std::string> g_written;
} // namespace

/** Takes the place of dfs::sys::write_atomic, which the linker wraps under its mangled name. */
extern "C" bool
__wrap__ZN3dfs3sys12write_atomicERKNSt10filesystem7__cxx114pathESt17basic_string_viewIcSt11char_traitsIcEE(
    const std::filesystem::path &path, std::string_view bytes) {
    g_written[path] = bytes;
    return true;
}

namespace {
constexpr uint64_t kVblank = 16683333; // NTSC field period in the guest kernel.
constexpr uint64_t kSecond = 1'000'000'000ull;
constexpr uint64_t kWakeJitter = 2'000'000;  // a host wakes up to 2 ms late
constexpr uint64_t kPresentCost = 3'000'000; // an upload plus present may take 3 ms

enum Mode { Auto, Hz30, Hz60, Hz120, Unlocked };

TsOptions options_for(Mode mode) {
    TsOptions options;
    const int caps[] = {kFrameLimitAuto, 30, 60, 120, kFrameLimitUnlimited};
    options.frame_limit = caps[mode];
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
        if (owed && pacer.due(now, options, 60000)) {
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

/** What a report prints, caught in memory. */
template <class Report> std::string printed(const Report &report) {
    char text[4096]{};
    std::FILE *sink = fmemopen(text, sizeof text, "w");
    assert(sink);
    report.report(sink);
    std::fclose(sink);
    return text;
}

/** The first line of a text that holds a needle, or nothing. */
std::string line_with(const std::string &text, const char *needle) {
    const size_t at = text.find(needle);
    if (at == std::string::npos)
        return {};
    const size_t start = text.rfind('\n', at) + 1;
    return text.substr(start, text.find('\n', at) - start);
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
    const std::string report = printed(t);
    const std::string startup_line = report.substr(0, report.find('\n'));
    assert(startup_line.find("telemetry: window=startup fields=3 worst_cpu_ms=12.000") !=
           std::string::npos);
    assert(startup_line.find(" gs_ms p50=4.000 p99=25.000 max=25.000 readout_ms p50=0.000") !=
           std::string::npos);
    assert(line_with(report, "telemetry: window=steady fields=2") != "");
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
    const std::filesystem::path dir = "/user";
    const dfs::sys::FrameTelemetry run = run_at_period(kVblank);
    g_written.clear();
    assert(dfs::sys::write_telemetry_report(run, kVblank, dir));
    const std::filesystem::path file = dir / "telemetry.txt";
    assert(dfs::sys::telemetry_path(dir) == file);
    assert(g_written.size() == 1 &&
           g_written[file] == dfs::sys::telemetry_report_text(run, kVblank));
    g_written.clear();
    dfs::sys::Diagnostics settings;
    dfs::sys::set_diagnostics(settings);
    assert(!dfs::sys::write_telemetry_if_enabled(run, kVblank, dir));
    assert(g_written.empty());
    settings.telemetry_fields = 4;
    dfs::sys::set_diagnostics(settings);
    assert(dfs::sys::write_telemetry_if_enabled(run, kVblank, dir));
    assert(g_written.count(file) == 1);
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
    const dfs::test::GpuP99 with_timer =
        dfs::test::parse_gpu_p99(line_with(printed(timed), "window=steady").c_str());
    assert(with_timer.reading == dfs::test::GpuReading::Value);
    assert(std::fabs(with_timer.ms - double(kSlowNs) / 1e6) < 1e-3);
    const dfs::test::GpuP99 without =
        dfs::test::parse_gpu_p99(line_with(printed(untimed), "window=steady").c_str());
    assert(without.reading == dfs::test::GpuReading::Unavailable);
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
            const dfs::test::GpuP99 held = dfs::test::parse_gpu_p99(printed(ring).c_str());
            assert(held.reading == dfs::test::GpuReading::Value);
            assert(std::fabs(held.ms - double(gpu_ns) / 1e6) < 1e-9);
            const FrameTelemetry::Window window = fields.steady();
            assert(window.gpu_timer && window.gpu.p50 == gpu_ns && window.gpu.max == gpu_ns);
        }
    }
    FrameRing untimed;
    untimed.push({kSecond});
    assert(dfs::test::parse_gpu_p99(printed(untimed).c_str()).reading ==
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
        const std::optional<uint64_t> sample = frames.at(shown - 1).gpu_ns;
        assert(sample.has_value() == (ns != 0) && sample.value_or(0) == ns);
        assert(thread.gpu_ns() == sample);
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
        for (uint64_t t = 0; t < 3 * kSecond; t += 79193) {
            clock.advance(origin + t);
            const TickAlpha a = clock.alpha(origin + t);
            const double v = a.value();
            assert(a.rem < a.len && v >= 0.0 && v < 1.0);
            assert(a.len == tick_start_ns(tick_at(t, rate) + 1, rate) -
                                tick_start_ns(tick_at(t, rate), rate));
            assert(tick_start_ns(tick_at(t, rate), rate) + a.rem == t);
            ++checked;
        }
        assert(checked > 10000);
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
    assert(find_floors("synthetic_cap60") && find_floors("synthetic_stall250") &&
           !find_floors("nothing"));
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

} // namespace

int main() {
    test_begin();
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
    timing_ring();
    gpu_time_log();
    presenter_gpu_time();
    return test_finish();
}
