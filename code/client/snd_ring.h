// SPDX-License-Identifier: GPL-3.0-or-later
// The host audio ring between the guest tick clock, which pushes one tick of frames at a time, and
// the device callback, which pulls small blocks on its own clock. The caller holds the lock.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dfs::client {
/**
 * Decouples the guest tick clock from the device clock so a late start or a pause never becomes
 * crackle in the sound.
 *
 * The ring is a jitter buffer. It plays silence until it holds prime_frames plus the device's
 * largest block, and it builds that buffer again after a genuine gap.
 *
 * The device clock is not the tick clock. The ring reads through a fractional linear resampler
 * whose step is the nominal ratio of mix rate to device rate times a slow trim. The trim follows
 * the smoothed ring fill against its target: a device that runs fast drains the ring, so the ring
 * reads a little slower, and the other way round. The fill therefore settles near its target and
 * neither underruns nor drops frames. The ring has no fixed size: it grows to hold what the
 * producer pushed.
 */
class AudioRing {
  public:
    /** Two NTSC fields at 48 kHz, the most the guest clock may owe at once. */
    static constexpr size_t kTwoFields = 1602;
    /** The trim limit in parts per million of the step. */
    static constexpr int64_t kMaxTrimPpm = 5000;
    /** The fill smoothing time in frames. */
    static constexpr int64_t kFilterFrames = 24000;
    /** The fill error in frames that asks for a trim of one part in one. */
    static constexpr int64_t kSpanFrames = 48000;

    /** Builds a ring whose first allocation is capacity_frames and that primes at prime_frames. */
    explicit AudioRing(size_t capacity_frames, size_t prime_frames = kTwoFields)
        : ring_(std::max<size_t>(capacity_frames, 1) * 2), capacity_(ring_.size() / 2),
          prime_(prime_frames) {}

    /** Sets the nominal ratio of the rate the guest mixes at over the rate the device plays at. */
    void set_rates(uint32_t mix_hz, uint32_t device_hz) {
        if (mix_hz == 0 || device_hz == 0) {
            return;
        }
        nominal_ = (uint64_t(mix_hz) << kFractionBits) / device_hz;
        step_ = nominal_;
    }

    /** Appends stereo frames. The ring grows when it is full, so nothing is dropped. */
    void push(const int16_t *stereo, size_t frames) {
        if (frames == 0) {
            return;
        }
        if (count_ + frames > capacity_) {
            grow(count_ + frames);
        }
        for (size_t i = 0; i < frames; ++i) {
            ring_[write_ * 2] = stereo[i * 2];
            ring_[write_ * 2 + 1] = stereo[i * 2 + 1];
            write_ = (write_ + 1) % capacity_;
        }
        count_ += frames;
    }

    /** Fills want frames and returns those that came from the ring. The rest is silence. */
    size_t pull(int16_t *dst, size_t want) {
        block_ = std::max(block_, want);
        if (priming_ && !leave_priming()) {
            std::memset(dst, 0, want * kBytesPerFrame);
            return 0;
        }
        follow_fill(want);
        size_t used = 0; // whole frames the read position moved past
        const size_t made = read_frames(dst, want, used);
        if (made < want) {
            // A genuine gap: the ring ran dry. Play silence and build the buffer again.
            ++underruns_;
            priming_ = true;
            std::memset(dst + made * 2, 0, (want - made) * kBytesPerFrame);
            frac_ = 0;
            used = std::min(used, count_);
        }
        read_ = (read_ + used) % capacity_;
        count_ -= used;
        return made;
    }

    /** Forgets the audio and the trim, as a pause, flush or new run needs, and primes again. */
    void clear() {
        read_ = write_ = count_ = 0;
        priming_ = true;
        frac_ = 0;
        filtered_ = 0;
        trim_ppm_ = 0;
        step_ = nominal_;
    }
    /** The frames held now. */
    size_t count() const {
        return count_;
    }
    /** The frames the ring can hold before it grows. */
    size_t capacity() const {
        return capacity_;
    }
    /** True while the ring plays silence and fills. */
    bool priming() const {
        return priming_;
    }
    /** The fill the trim steers toward, in frames. */
    size_t target() const {
        return prime_ + block_;
    }
    /** The trim now, in parts per million of the nominal step. */
    int64_t trim_ppm() const {
        return trim_ppm_;
    }
    /** Pulls that came up short and played silence inside the sound. */
    uint64_t underruns() const {
        return underruns_;
    }

  private:
    static constexpr unsigned kFractionBits = 32;
    /** The mask that keeps the fraction of the read position and drops the whole frames. */
    static constexpr uint64_t kFractionMask = 0xffffffffull;
    static constexpr unsigned kFillBits = 16;
    static constexpr size_t kBytesPerFrame = 4;
    static constexpr int64_t kMillion = 1000000;

    /** Ends priming once the ring holds the target fill. False while it still fills. */
    bool leave_priming() {
        const size_t goal = prime_ + block_;
        if (count_ < goal) {
            return false;
        }
        priming_ = false;
        filtered_ = int64_t(goal) << kFillBits;
        trim_ppm_ = 0;
        step_ = nominal_;
        frac_ = 0;
        return true;
    }

    /** Moves the trim along the smoothed fill. The filter is slow, so the step changes by a hair.
     */
    void follow_fill(size_t want) {
        filtered_ += ((int64_t(count_) << kFillBits) - filtered_) * int64_t(want) /
                     (int64_t(want) + kFilterFrames);
        const int64_t error = (filtered_ >> kFillBits) - int64_t(prime_ + block_);
        trim_ppm_ = std::clamp<int64_t>(error * kMillion / kSpanFrames, -kMaxTrimPpm, kMaxTrimPpm);
        step_ = uint64_t(int64_t(nominal_) + (int64_t(nominal_) * trim_ppm_) / kMillion);
    }

    /** Resamples up to want frames into dst and reports the whole frames the read moved past. */
    size_t read_frames(int16_t *dst, size_t want, size_t &used) {
        size_t made = 0;
        while (made < want) {
            // An output frame blends frame used and used + 1 unless it sits exactly on the first.
            if (count_ - used < (frac_ != 0 ? 2u : 1u)) {
                break;
            }
            const size_t a = (read_ + used) % capacity_;
            const size_t b = (a + 1) % capacity_;
            for (size_t ch = 0; ch < 2; ++ch) {
                const int32_t x = ring_[a * 2 + ch];
                const int32_t y = frac_ != 0 ? ring_[b * 2 + ch] : x;
                dst[made * 2 + ch] =
                    int16_t(x + int32_t(((int64_t(y) - x) * int64_t(frac_)) >> kFractionBits));
            }
            ++made;
            frac_ += step_;
            used += size_t(frac_ >> kFractionBits);
            frac_ &= kFractionMask;
        }
        return made;
    }

    /** Doubles the storage until need frames fit and lays the frames out from the start. */
    void grow(size_t need) {
        size_t cap = capacity_;
        while (cap < need) {
            cap *= 2;
        }
        std::vector<int16_t> bigger(cap * 2);
        for (size_t i = 0; i < count_; ++i) {
            const size_t idx = (read_ + i) % capacity_;
            bigger[i * 2] = ring_[idx * 2];
            bigger[i * 2 + 1] = ring_[idx * 2 + 1];
        }
        ring_.swap(bigger);
        capacity_ = cap;
        read_ = 0;
        write_ = count_ % capacity_;
    }

    std::vector<int16_t> ring_;
    size_t capacity_, prime_;
    size_t block_ = 0;
    bool priming_ = true;
    size_t read_ = 0, write_ = 0, count_ = 0;
    uint64_t underruns_ = 0;
    // Q32 steps: the nominal read step per output frame, the trimmed one, and the fraction past
    // frame read_.
    uint64_t nominal_ = 1ull << kFractionBits, step_ = 1ull << kFractionBits, frac_ = 0;
    int64_t filtered_ = 0; // Q16 smoothed fill in frames
    int64_t trim_ppm_ = 0;
};
} // namespace dfs::client
