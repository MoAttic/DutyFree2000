// SPDX-License-Identifier: GPL-3.0-or-later
// The audio side of the rational tick clock. A tick is one guest field: 60000/1001 Hz NTSC or 50 Hz
// PAL. The frames a tick owes at the mix rate are an exact integer ratio, so the mixer produces the
// same count of frames over any run and never drifts from the tick clock, whatever the host device
// clock does.
#pragma once
#include <cstddef>
#include <cstdint>

namespace dfs::client {
class TickCadence {
  public:
    // A tick rate of num/den Hz. NTSC is 60000/1001 and PAL is 50/1.
    static constexpr uint64_t kNtscNum = 60000, kNtscDen = 1001;
    static constexpr uint64_t kPalNum = 50, kPalDen = 1;
    // The two field periods the guest reports, in whole nanoseconds.
    static constexpr uint64_t kNtscFieldNs = 16683333, kPalFieldNs = 20000000;

    constexpr TickCadence(uint64_t rate_hz = 48000, uint64_t num = kNtscNum,
                          uint64_t den = kNtscDen)
        : rate_(rate_hz), num_(num ? num : 1), den_(den) {}

    // The cadence for a field period in nanoseconds. The two guest periods map to their exact
    // rational rates. Any other period is a rate of 1e9 over the period.
    static constexpr TickCadence for_period_ns(uint64_t rate_hz, uint64_t period_ns) {
        if (period_ns == kPalFieldNs)
            return TickCadence(rate_hz, kPalNum, kPalDen);
        if (period_ns == kNtscFieldNs)
            return TickCadence(rate_hz, kNtscNum, kNtscDen);
        return TickCadence(rate_hz, 1000000000ull, period_ns);
    }

    // The frames the next tick owes. The remainder carries to the following tick, so nothing is
    // rounded away.
    size_t next() {
        acc_ += rate_ * den_;
        const size_t frames = size_t(acc_ / num_);
        acc_ %= num_;
        ++ticks_;
        frames_ += frames;
        return frames;
    }
    void reset() {
        acc_ = ticks_ = frames_ = 0;
    }

    uint64_t ticks() const {
        return ticks_;
    }
    uint64_t frames() const {
        return frames_;
    }
    // The carried remainder in units of 1/num frame, always under num.
    uint64_t remainder() const {
        return acc_;
    }
    uint64_t num() const {
        return num_;
    }
    uint64_t den() const {
        return den_;
    }

  private:
    uint64_t rate_, num_, den_;
    uint64_t acc_ = 0, ticks_ = 0, frames_ = 0;
};
} // namespace dfs::client
