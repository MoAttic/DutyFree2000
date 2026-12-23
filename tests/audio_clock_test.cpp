// SPDX-License-Identifier: GPL-3.0-or-later
// The rational tick clock cadence and the trimmed audio ring. The cadence owes exact frames with
// zero drift. The ring follows a host device clock that runs fast or slow without an underrun or a
// drop, and resets cleanly on a pause.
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

uint32_t next_random(uint32_t &state) {
    return state = state * 1664525u + 1013904223u;
}

void cadence_has_zero_drift() {
    // NTSC: 48000 * 1001 / 60000 = 800.8 frames, so every five ticks owe exactly 4004.
    TickCadence ntsc(kRate, TickCadence::kNtscNum, TickCadence::kNtscDen);
    uint64_t total = 0;
    for (uint64_t tick = 1; tick <= 2000; ++tick) {
        const size_t frames = ntsc.next();
        assert(frames == 800 || frames == 801);
        total += frames;
        assert(total == tick * kRate * 1001 / 60000);
        if (tick % 5 == 0)
            assert(total == tick / 5 * 4004 && ntsc.remainder() == 0);
    }
    assert(total == 1601600 && ntsc.frames() == total && ntsc.ticks() == 2000);
    // PAL: 48000 / 50 = 960 frames every tick.
    TickCadence pal(kRate, TickCadence::kPalNum, TickCadence::kPalDen);
    for (uint64_t tick = 1; tick <= 2000; ++tick)
        assert(pal.next() == 960);
    assert(pal.frames() == 1920000 && pal.remainder() == 0);
    // The guest field periods choose the exact cadence, not a rounded one.
    TickCadence by_ntsc = TickCadence::for_period_ns(kRate, 16683333);
    TickCadence by_pal = TickCadence::for_period_ns(kRate, 20000000);
    for (int i = 0; i < 2000; ++i) {
        by_ntsc.next();
        by_pal.next();
    }
    assert(by_ntsc.frames() == 1601600 && by_pal.frames() == 1920000);
    // A reset starts the same sequence again.
    by_ntsc.reset();
    assert(by_ntsc.ticks() == 0 && by_ntsc.frames() == 0 && by_ntsc.remainder() == 0);
    TickCadence fresh = TickCadence::for_period_ns(kRate, 16683333);
    for (int i = 0; i < 100; ++i)
        assert(by_ntsc.next() == fresh.next());
    std::printf("audio clock cadence ntsc=%llu pal=%llu\n", (unsigned long long)total,
                (unsigned long long)pal.frames());
}

struct Result {
    uint64_t underruns = 0;
    uint64_t pushed = 0;
    size_t most_queued = 0, capacity = 0;
    double late_trim_mean = 0;
    int64_t max_trim_step = 0;
    int64_t final_trim = 0;
};

// Runs seconds of host time. The producer pushes the NTSC or PAL cadence on the exact tick grid,
// each push up to jitter_ns late. The device pulls blocks on its own clock, skew_ppm parts per
// million fast when positive.
Result run(bool pal, int64_t skew_ppm, size_t block, uint64_t seconds, uint64_t jitter_ns) {
    AudioRing ring(kInitialCapacity);
    TickCadence cadence = pal ? TickCadence(kRate, TickCadence::kPalNum, TickCadence::kPalDen)
                              : TickCadence(kRate, TickCadence::kNtscNum, TickCadence::kNtscDen);
    Result result;
    uint32_t seed = 11;
    std::vector<int16_t> field(2 * 1024, 1), out(2 * block);
    const double end = double(seconds);
    const double device_hz = double(kRate) * (1.0 + double(skew_ppm) * 1e-6);
    uint64_t tick = 0, pull = 0;
    int64_t last_trim = 0, trim_sum = 0, trim_n = 0;
    auto tick_time = [&](uint64_t n) {
        const double exact = pal ? double(n) / 50.0 : double(n) * 1001.0 / 60000.0;
        return exact + double(next_random(seed) % (jitter_ns + 1)) * 1e-9;
    };
    double next_push = tick_time(1), next_pull = 0;
    while (std::min(next_push, next_pull) < end) {
        if (next_push <= next_pull) {
            const size_t frames = cadence.next();
            ring.push(field.data(), frames);
            result.pushed += frames;
            next_push = tick_time(++tick + 1);
        } else {
            ring.pull(out.data(), block);
            ++pull;
            next_pull = double(pull * block) / device_hz;
            if (!ring.priming()) {
                const int64_t trim = ring.trim_ppm();
                result.max_trim_step =
                    std::max<int64_t>(result.max_trim_step, std::llabs(trim - last_trim));
                last_trim = trim;
                if (next_pull > end - 20.0) {
                    trim_sum += trim;
                    ++trim_n;
                }
            }
        }
        result.most_queued = std::max(result.most_queued, ring.count());
    }
    result.underruns = ring.underruns();
    result.capacity = ring.capacity();
    result.final_trim = last_trim;
    result.late_trim_mean = trim_n ? double(trim_sum) / double(trim_n) : 0;
    // The producer pushed exactly what the cadence owed.
    assert(result.pushed == cadence.frames());
    return result;
}

void follows_device_skew() {
    for (bool pal : {false, true}) {
        for (size_t block : {size_t(240), size_t(1024)}) {
            for (int64_t skew : {int64_t(3000), int64_t(-3000)}) {
                const Result r = run(pal, skew, block, 90, 3000000);
                std::printf("audio clock %s block=%zu skew=%lld underruns=%llu trim_mean=%.0f "
                            "max_step=%lld queued=%zu\n",
                            pal ? "pal" : "ntsc", block, (long long)skew,
                            (unsigned long long)r.underruns, r.late_trim_mean,
                            (long long)r.max_trim_step, r.most_queued);
                // No gap inside the sound and no growth of the ring, so no frame was dropped
                // either.
                assert(r.underruns == 0);
                assert(r.capacity == kInitialCapacity);
                assert(r.most_queued <= 4 * 801 + block + 600);
                // The trim settles on the opposite of the skew: a fast device reads each source
                // frame slower.
                assert(std::abs(r.late_trim_mean + double(skew)) <= 150.0);
                // And it got there smoothly: no pull moved the step by more than 0.2 percent.
                assert(r.max_trim_step <= 2000);
                assert(std::llabs(r.final_trim) <= AudioRing::kMaxTrimPpm);
            }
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
    follows_device_skew();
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
