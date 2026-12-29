// SPDX-License-Identifier: GPL-3.0-or-later
// The rational tick clock cadence: it owes exact frames with zero drift. The envelope of a voice
// against times that a separate model of the chip gave.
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
/** The registers of a voice as the envelope and the key events read them. */
struct Regs {
    uint16_t adsr1 = 0, adsr2 = 0;
    uint32_t ssa = 0, lsa = 0;
    bool lsa_set = false, released = false;
    uint64_t key_on_seq = 1, key_off_seq = 0;
};

/** The registers as the game sends them for the five numbers of a sound. */
Regs sound_of(unsigned attack, unsigned decay, unsigned sustain, unsigned level, unsigned release) {
    Regs regs;
    regs.adsr1 = static_cast<uint16_t>(0x8000u | (attack << 8) | (decay << 4) | level);
    regs.adsr2 = static_cast<uint16_t>(0xc020u | (sustain << 6) | release);
    return regs;
}

/** The frames until the level of a voice is at most the wanted one. */
uint64_t frames_down_to(dfs::client::VoiceCursor &at, const Regs &regs, int level) {
    uint64_t frames = 0;
    for (; at.level > level; ++frames) {
        (void)dfs::client::step_envelope(at, regs);
    }
    return frames;
}

/** A voice at full level in a phase. */
dfs::client::VoiceCursor full_voice(dfs::client::EnvelopePhase phase) {
    dfs::client::VoiceCursor at;
    at.playing = true;
    at.stage = phase;
    at.level = dfs::client::kEnvelopeMax;
    return at;
}

/** The levels 20 dB and 40 dB under the full one. */
constexpr int kDown20 = 3276, kDown40 = 327;

/** A release falls along the curve of the chip. Rate 13 is what nearly every sound of the game has,
 *  655 ms to -20 dB and 900 ms to -40 dB. */
void a_release_takes_its_time() {
    struct Row {
        unsigned rate;
        uint64_t down20, down40, silent;
    };
    constexpr Row rows[] = {
        {0, 4, 7, 15}, {5, 146, 287, 433}, {10, 4261, 6596, 6923}, {13, 31424, 43220, 44528}};
    for (const Row &row : rows) {
        const Regs regs = sound_of(0, 15, 127, 15, row.rate);
        auto at = full_voice(dfs::client::EnvelopePhase::kRelease);
        const uint64_t down20 = frames_down_to(at, regs, kDown20);
        const uint64_t down40 = down20 + frames_down_to(at, regs, kDown40);
        CHECK(down20 == row.down20 && down40 == row.down40 && at.playing);
        CHECK(down40 + frames_down_to(at, regs, 0) == row.silent && !at.playing);
    }
    // A linear release of the same rate.
    Regs linear = sound_of(0, 15, 127, 15, 13);
    linear.adsr2 = static_cast<uint16_t>(linear.adsr2 & ~0x20u);
    auto at = full_voice(dfs::client::EnvelopePhase::kRelease);
    CHECK(frames_down_to(at, linear, 0) == 16384 && !at.playing);
    // The gongs release at rate 26, which moves once in 32768 frames.
    const Regs gong = sound_of(0, 15, 62, 15, 26);
    at = full_voice(dfs::client::EnvelopePhase::kRelease);
    for (int i = 0; i < 48000 * 2; ++i) {
        CHECK(dfs::client::step_envelope(at, gong));
    }
    CHECK(at.level == 0x7fff - 2 * 8);
}

/** A sustain falls at its rate, stays a playing voice at the end, and holds at the last rate. */
void a_sustain_falls_or_holds() {
    struct Row {
        unsigned rate;
        uint64_t down20, down40, silent;
    };
    constexpr Row rows[] = {{0, 4, 7, 15},
                            {40, 4261, 6596, 6923},
                            {62, 161648, 208832, 214064},
                            {64, 251392, 345760, 356224},
                            {66, 323296, 417664, 428128}};
    for (const Row &row : rows) {
        const Regs regs = sound_of(0, 15, row.rate, 15, 13);
        auto at = full_voice(dfs::client::EnvelopePhase::kSustain);
        const uint64_t down20 = frames_down_to(at, regs, kDown20);
        const uint64_t down40 = down20 + frames_down_to(at, regs, kDown40);
        CHECK(down20 == row.down20 && down40 == row.down40);
        CHECK(down40 + frames_down_to(at, regs, 0) == row.silent && at.playing);
    }
    const Regs held = sound_of(0, 15, 127, 15, 13);
    auto at = full_voice(dfs::client::EnvelopePhase::kSustain);
    for (int i = 0; i < 48000 * 2; ++i) {
        CHECK(dfs::client::step_envelope(at, held));
    }
    CHECK(at.level == 0x7fff);
}

/** An attack rises to the top, slower near it, and a decay falls to the sustain level. */
void an_attack_and_a_decay_reach_their_levels() {
    using dfs::client::EnvelopePhase;
    struct Row {
        unsigned rate;
        uint64_t exponential, linear;
    };
    constexpr Row rows[] = {{0, 6, 3}, {20, 131, 74}, {40, 4096, 2341}, {60, 131056, 74896}};
    for (const Row &row : rows) {
        for (const bool linear : {false, true}) {
            Regs regs = sound_of(row.rate, 15, 127, 15, 13);
            regs.adsr1 = static_cast<uint16_t>(linear ? regs.adsr1 & 0x7fffu : regs.adsr1);
            dfs::client::VoiceCursor at;
            CHECK(dfs::client::sync_cursor_keys(at, regs) && at.level == 0);
            uint64_t frames = 0;
            for (; at.stage == EnvelopePhase::kAttack; ++frames) {
                CHECK(dfs::client::step_envelope(at, regs));
            }
            CHECK(frames == (linear ? row.linear : row.exponential) && at.level == 0x7fff);
        }
    }
    struct Fall {
        unsigned level;
        uint64_t frames;
    };
    constexpr Fall falls[] = {{0, 4875}, {7, 1358}, {11, 569}, {14, 128}};
    for (const Fall &fall : falls) {
        const Regs regs = sound_of(0, 10, 127, fall.level, 13);
        auto at = full_voice(EnvelopePhase::kDecay);
        uint64_t frames = 0;
        for (; at.stage == EnvelopePhase::kDecay; ++frames) {
            CHECK(dfs::client::step_envelope(at, regs));
        }
        const int target = (static_cast<int>(fall.level) + 1) * 0x800;
        CHECK(frames == fall.frames && at.level <= target && at.level > target - 0x100);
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
    a_release_takes_its_time();
    a_sustain_falls_or_holds();
    an_attack_and_a_decay_reach_their_levels();
    std::printf("audio clock ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
