// SPDX-License-Identifier: GPL-3.0-or-later
// The host audio ring under a guest field clock that pushes one field of frames with wakeup jitter
// and a device that pulls small blocks on its own clock. Once playback has started the device never
// plays a gap of silence.
#include "client/snd_ring.h"
#include "dfs_check.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <string_view>
#include <vector>

using dfs::client::AudioRing;

namespace {
constexpr uint64_t kField = 16683333;
constexpr uint64_t kRate = 48000;

struct Result {
    uint64_t underruns = 0;
    size_t most_queued = 0;
    uint64_t played = 0;
};

uint32_t next_random(uint32_t &state) {
    return state = state * 1664525u + 1013904223u;
}

// Runs seconds of host time. The field clock wakes up to jitter_ns late and owes at most two
// fields, like the kernel. A stall of stall_ns at stall_at_ns delays the producer only.
Result run(uint64_t seconds, uint64_t jitter_ns, size_t block, uint64_t stall_at_ns = 0,
           uint64_t stall_ns = 0) {
    AudioRing ring(32768);
    Result result;
    uint32_t seed = 7;
    uint64_t next_field = kField, field_acc = 0, next_pull = 0;
    const uint64_t pull_period = block * 1000000000ull / kRate;
    std::vector<int16_t> field(2 * 1024, 1), out(2 * block);
    const uint64_t end = seconds * 1000000000ull;
    bool stalled = false;
    uint64_t producer_ready = 0, wake = next_field;
    for (uint64_t now = 0; now < end; now += 250000) {
        if (stall_ns && !stalled && now >= stall_at_ns) {
            producer_ready = now + stall_ns;
            stalled = true;
        }
        // The field schedule stays on its grid. Only the wakeup to serve it is late.
        if (now >= wake && now >= producer_ready) {
            uint32_t owed = uint32_t(1 + (now - next_field) / kField);
            next_field += owed * kField;
            if (owed > 2) {
                owed = 2;
                next_field = now + kField;
            }
            for (uint32_t i = 0; i < owed; ++i) {
                field_acc += kRate * kField;
                const size_t frames = size_t(field_acc / 1000000000ull);
                field_acc %= 1000000000ull;
                ring.push(field.data(), frames);
            }
            wake = next_field + next_random(seed) % (jitter_ns + 1);
        }
        if (now >= next_pull) {
            result.played += ring.pull(out.data(), block);
            next_pull += pull_period;
        }
        result.most_queued = std::max(result.most_queued, ring.count());
    }
    result.underruns = ring.underruns();
    return result;
}
} // namespace

// A low latency device (AAudio, 240 frames every 5 ms) against fields that wake up to 4 ms late.
static void mobile_device() {
    const Result mobile = run(14, 4000000, 240);
    std::printf("audio ring mobile underruns=%llu most_queued=%zu\n",
                (unsigned long long)mobile.underruns, mobile.most_queued);
    assert(mobile.underruns == 0);
    // The ring holds a small jitter buffer, never a growing backlog: at most four fields of
    // latency.
    assert(mobile.most_queued <= 4 * 801);
}

// A desktop device that pulls 1024 frames at a time.
static void desktop_device() {
    const Result desktop = run(14, 2000000, 1024);
    std::printf("audio ring desktop underruns=%llu most_queued=%zu\n",
                (unsigned long long)desktop.underruns, desktop.most_queued);
    assert(desktop.underruns == 0);
    assert(desktop.most_queued <= 4 * 801 + 1024);
}

// A 200 ms producer stall underruns once, then the ring builds its buffer again before it plays on.
static void producer_stall() {
    const Result stall = run(14, 4000000, 240, 5000000000ull, 200000000ull);
    std::printf("audio ring stall underruns=%llu\n", (unsigned long long)stall.underruns);
    assert(stall.underruns == 1);
}

// Each run takes a third of the CPU budget or more, so CTest runs the three cases as tests of their
// own and the case comes from the command line.
static int test_main(int argc, char **argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "mobile") {
        mobile_device();
    } else if (mode == "desktop") {
        desktop_device();
    } else if (mode == "stall") {
        producer_stall();
    } else {
        std::fprintf(stderr, "usage: audio_ring_test mobile|desktop|stall\n");
        return 2;
    }
    std::printf("audio ring ok\n");
    return 0;
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
