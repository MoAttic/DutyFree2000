// SPDX-License-Identifier: GPL-3.0-or-later
// The rational tick clock cadence: it owes exact frames with zero drift.
#include "client/snd_clock.h"
#include "client/snd_ring.h"
#include "dfs_check.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>

using dfs::client::TickCadence;

namespace {
constexpr uint64_t kRate = 48000;

void cadence_has_zero_drift() {
    // NTSC: 48000 * 1001 / 60000 = 800.8 frames, so every five ticks owe exactly 4004.
    TickCadence ntsc(kRate, TickCadence::kNtscNum, TickCadence::kNtscDen);
    uint64_t total = 0;
    for (uint64_t tick = 1; tick <= 10000; ++tick) {
        const size_t frames = ntsc.next();
        assert(frames == 800 || frames == 801);
        total += frames;
        assert(total == tick * kRate * 1001 / 60000);
        if (tick % 5 == 0)
            assert(total == tick / 5 * 4004 && ntsc.remainder() == 0);
    }
    assert(total == 8008000 && ntsc.frames() == total && ntsc.ticks() == 10000);
    // PAL: 48000 / 50 = 960 frames every tick.
    TickCadence pal(kRate, TickCadence::kPalNum, TickCadence::kPalDen);
    for (uint64_t tick = 1; tick <= 10000; ++tick)
        assert(pal.next() == 960);
    assert(pal.frames() == 9600000 && pal.remainder() == 0);
    // The guest field periods choose the exact cadence, not a rounded one.
    TickCadence by_ntsc = TickCadence::for_period_ns(kRate, 16683333);
    TickCadence by_pal = TickCadence::for_period_ns(kRate, 20000000);
    for (int i = 0; i < 10000; ++i) {
        by_ntsc.next();
        by_pal.next();
    }
    assert(by_ntsc.frames() == 8008000 && by_pal.frames() == 9600000);
    // A reset starts the same sequence again.
    by_ntsc.reset();
    assert(by_ntsc.ticks() == 0 && by_ntsc.frames() == 0 && by_ntsc.remainder() == 0);
    TickCadence fresh = TickCadence::for_period_ns(kRate, 16683333);
    for (int i = 0; i < 100; ++i)
        assert(by_ntsc.next() == fresh.next());
    std::printf("audio clock cadence ntsc=%llu pal=%llu\n", (unsigned long long)total,
                (unsigned long long)pal.frames());
}

constexpr uint64_t kOddRateFastHz = 984;
constexpr uint64_t kOddRateSlowHz = 37;
constexpr uint64_t kOddRateSeconds = 10;

// A dynamic tick rate that is neither NTSC nor PAL still owes exact frames: the running total
// after every tick is the floor of the ideal total, and a whole number of seconds is exact.
void cadence_follows_arbitrary_rates() {
    for (uint64_t hz : {kOddRateFastHz, kOddRateSlowHz}) {
        TickCadence cadence(kRate, hz, 1);
        const uint64_t ticks = hz * kOddRateSeconds;
        for (uint64_t tick = 1; tick <= ticks; ++tick) {
            const size_t frames = cadence.next();
            assert(frames == kRate / hz || frames == kRate / hz + 1);
            assert(cadence.frames() == tick * kRate / hz);
        }
        assert(cadence.frames() == kOddRateSeconds * kRate && cadence.remainder() == 0);
    }
    // The same rates given as a period in nanoseconds use the rate of one over the period.
    for (uint64_t hz : {kOddRateFastHz, kOddRateSlowHz}) {
        const uint64_t period_ns = TickCadence::kNsPerSecond / hz;
        TickCadence cadence = TickCadence::for_period_ns(kRate, period_ns);
        const uint64_t ticks = hz * kOddRateSeconds;
        for (uint64_t tick = 1; tick <= ticks; ++tick) {
            cadence.next();
            assert(cadence.frames() == tick * kRate * period_ns / TickCadence::kNsPerSecond);
        }
    }
}
/** A loud sum is turned down at once on both channels, held, and given back bit exact. */
void limiter_turns_down_and_recovers() {
    using namespace dfs::client;
    Limiter limiter;
    MixMeter meter;
    std::array<int16_t, 2> out{};
    const auto frame = [&](float left, float right) {
        const std::array<StereoLevel, kBusCount> buses = {StereoLevel{left, right},
                                                          StereoLevel{left, right}, StereoLevel{}};
        limiter.frame(buses, out.data(), meter);
    };
    frame(1000.0f, -1000.0f);
    assert(out[0] == 1000 && out[1] == -1000);
    // Twice the ceiling after the headroom: half the gain, on the quiet channel too.
    frame(2 * kCeiling, -1000.0f);
    assert(out[0] == 31655 && out[1] == -500);
    assert(meter.sum_peak == 2 * kCeiling && meter.limiter_touches == 1);
    for (uint32_t i = 0; i < kHoldFrames; ++i) {
        frame(1000.0f, 1000.0f);
        assert(out[0] == 500);
    }
    frame(1000.0f, 1000.0f);
    assert(out[0] == 500);
    // One second is ten time constants, after which the sound is as it came.
    for (uint32_t i = 0; i < 48000; ++i) {
        frame(1000.0f, 1000.0f);
    }
    assert(out[0] == 1000 && out[1] == 1000);
    frame(-2 * kCeiling, 0.0f);
    assert(out[0] == -31655 && meter.limiter_touches == 2);
    assert(meter.mix_clipped[0] == 0 && meter.mix_clipped[1] == 0);
}
} // namespace

static int test_main() {
    cadence_has_zero_drift();
    cadence_follows_arbitrary_rates();
    limiter_turns_down_and_recovers();
    std::printf("audio clock ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
