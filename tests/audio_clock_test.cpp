// SPDX-License-Identifier: GPL-3.0-or-later
// The rational tick clock cadence and the trimmed audio ring. The cadence owes exact frames with
// zero drift. The ring resamples by the nominal ratio and resets cleanly on a pause. The long
// device skew simulation lives in the audio skew harness test.
#include "client/snd_clock.h"
#include "client/snd_ring.h"
#include "dfs_check.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

using dfs::client::AudioRing;
using dfs::client::TickCadence;

namespace {
constexpr uint64_t kRate = 48000;
constexpr size_t kInitialCapacity = 32768;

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

void resamples_by_the_nominal_ratio() {
    std::vector<int16_t> ramp(2 * 64), out(2 * 4);
    for (int i = 0; i < 64; ++i)
        ramp[i * 2] = int16_t(i * 100), ramp[i * 2 + 1] = int16_t(-i * 100);
    // Equal rates read the frames untouched.
    AudioRing same(16, 8);
    same.push(ramp.data(), 64);
    assert(same.pull(out.data(), 4) == 4);
    for (int i = 0; i < 4; ++i)
        assert(out[i * 2] == i * 100 && out[i * 2 + 1] == -i * 100);
    // A mix at half the device rate blends between frames, and the ring grew past its first 16
    // frames to hold them.
    AudioRing half(16, 8);
    half.set_rates(24000, 48000);
    half.push(ramp.data(), 64);
    assert(half.capacity() >= 64);
    assert(half.pull(out.data(), 4) == 4);
    for (int i = 0; i < 4; ++i)
        assert(out[i * 2] == i * 50 && out[i * 2 + 1] == -i * 50);
}

void resets_on_pause_and_clear() {
    AudioRing ring(kInitialCapacity);
    TickCadence cadence = TickCadence::for_period_ns(kRate, 16683333);
    std::vector<int16_t> field(2 * 1024, 7), out(2 * 240);
    // A device that starts before any audio plays silence and counts no underrun.
    for (int i = 0; i < 10; ++i)
        assert(ring.pull(out.data(), 240) == 0);
    assert(ring.underruns() == 0 && ring.priming());
    uint64_t played = 0;
    for (int i = 0; i < 400; ++i) {
        ring.push(field.data(), cadence.next());
        for (int j = 0; j < 3; ++j)
            played += ring.pull(out.data(), 240);
    }
    assert(!ring.priming() && played > 0 && ring.underruns() == 0);
    // Make the trim move, then pause: clear forgets the audio, the trim and the playing state.
    for (int i = 0; i < 400; ++i)
        ring.push(field.data(), cadence.next());
    ring.pull(out.data(), 240);
    assert(ring.trim_ppm() != 0);
    ring.clear();
    cadence.reset();
    assert(ring.count() == 0 && ring.priming() && ring.trim_ppm() == 0);
    assert(ring.pull(out.data(), 240) == 0 && out[0] == 0 && out[479] == 0);
    // After the pause it primes again and plays on, with no underrun for the gap.
    uint64_t again = 0;
    for (int i = 0; i < 100; ++i) {
        ring.push(field.data(), cadence.next());
        for (int j = 0; j < 3; ++j)
            again += ring.pull(out.data(), 240);
    }
    assert(!ring.priming() && again > 0 && ring.underruns() == 0);
    // A genuine dry ring still plays silence in the sound and primes again.
    for (int i = 0; i < 100; ++i)
        ring.pull(out.data(), 240);
    assert(ring.underruns() == 1 && ring.priming());
    std::printf("audio clock reset ok\n");
}
} // namespace

static int test_main() {
    cadence_has_zero_drift();
    cadence_follows_arbitrary_rates();
    resamples_by_the_nominal_ratio();
    resets_on_pause_and_clear();
    std::printf("audio clock ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
