// SPDX-License-Identifier: GPL-3.0-or-later
// The audio ring follows a host device clock that runs fast or slow over ninety seconds of host
// time, without an underrun or a drop. It simulates long runs, so it belongs to the harness layer
// and the quick cadence checks stay in the audio clock unit test.
#include "client/snd_clock.h"
#include "client/snd_ring.h"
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
            for (int64_t skew :
                 {int64_t(0), int64_t(3000), int64_t(-3000), int64_t(1000), int64_t(-1000)}) {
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
} // namespace

int main() {
    follows_device_skew();
    std::printf("audio skew ok\n");
    return 0;
}
