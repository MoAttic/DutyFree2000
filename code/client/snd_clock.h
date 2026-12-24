// SPDX-License-Identifier: GPL-3.0-or-later
// The audio side of the rational tick clock. A tick is one guest field: 60000/1001 Hz NTSC or 50 Hz
// PAL. The frames a tick owes at the mix rate are an exact integer ratio, so the mixer produces the
// same count of frames over any run and never drifts from the tick clock, whatever the host device
// clock does.
#pragma once
#include <cstddef>
#include <cstdint>

namespace dfs::client {
/** Counts the whole mix frames each guest tick owes, carrying the remainder so none is lost. */
class TickCadence {
  public:
    /** The NTSC tick rate as a fraction of hertz. */
    static constexpr uint64_t kNtscNum = 60000, kNtscDen = 1001;
    /** The PAL tick rate as a fraction of hertz. */
    static constexpr uint64_t kPalNum = 50, kPalDen = 1;
    /** The two field periods the guest reports, in whole nanoseconds. */
    static constexpr uint64_t kNtscFieldNs = 16683333, kPalFieldNs = 20000000;
    /** Nanoseconds in a second, for a period that is neither guest field. */
    static constexpr uint64_t kNsPerSecond = 1000000000ull;
    /** The mix rate when none is named. */
    static constexpr uint64_t kDefaultRateHz = 48000;

    /** A tick rate of num/den hertz at a mix rate. NTSC is 60000/1001 and PAL is 50/1. */
    constexpr TickCadence(uint64_t rate_hz = kDefaultRateHz, uint64_t num = kNtscNum,
                          uint64_t den = kNtscDen)
        : rate_(rate_hz), num_(num != 0 ? num : 1), den_(den) {}

    /**
     * Builds the cadence for a field period in nanoseconds. The two guest periods map to their
     * exact rational rates. Any other period is a rate of 1e9 over the period.
     */
    static constexpr TickCadence for_period_ns(uint64_t rate_hz, uint64_t period_ns) {
        if (period_ns == kPalFieldNs) {
            return TickCadence(rate_hz, kPalNum, kPalDen);
        }
        if (period_ns == kNtscFieldNs) {
            return TickCadence(rate_hz, kNtscNum, kNtscDen);
        }
        return TickCadence(rate_hz, kNsPerSecond, period_ns);
    }

    /** Returns the frames the next tick owes. The remainder carries to the following tick. */
    size_t next() {
        acc_ += rate_ * den_;
        const auto frames = static_cast<size_t>(acc_ / num_);
        acc_ %= num_;
        ++ticks_;
        frames_ += frames;
        return frames;
    }
    /** Forgets the ticks, the frames and the remainder. */
    void reset() {
        acc_ = ticks_ = frames_ = 0;
    }

    /** The ticks counted. */
    uint64_t ticks() const {
        return ticks_;
    }
    /** The frames handed out. */
    uint64_t frames() const {
        return frames_;
    }
    /** The carried remainder in units of 1/num frame, always under num. */
    uint64_t remainder() const {
        return acc_;
    }
    /** Goes on from a saved remainder. It is under num, as every remainder is. */
    void resume_at(uint64_t remainder) {
        acc_ = remainder % num_;
    }
    /** The numerator of the tick rate. */
    uint64_t num() const {
        return num_;
    }
    /** The denominator of the tick rate. */
    uint64_t den() const {
        return den_;
    }

  private:
    uint64_t rate_, num_, den_;
    uint64_t acc_ = 0, ticks_ = 0, frames_ = 0;
};
} // namespace dfs::client
