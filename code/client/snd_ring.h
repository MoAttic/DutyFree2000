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
// The ring is a jitter buffer. It plays silence until it holds prime_frames plus the device's
// largest block, and it builds that buffer again after a genuine gap, so a late start or a pause
// never becomes crackle in the sound.
//
// The device clock is not the tick clock. The ring reads through a fractional linear resampler
// whose step is the nominal ratio of mix rate to device rate times a slow trim. The trim follows
// the smoothed ring fill against its target: a device that runs fast drains the ring, so the ring
// reads a little slower, and the other way round. The fill therefore settles near its target and
// neither underruns nor drops frames. The ring has no fixed size: it grows to hold what the
// producer pushed.
class AudioRing {
  public:
    // Two NTSC fields at 48 kHz, the most the guest clock may owe at once.
    static constexpr size_t kTwoFields = 1602;
    // The trim limit in parts per million of the step, the fill smoothing time in frames and the
    // fill error in frames that asks for a trim of one part in one. A device clock off by 0.3
    // percent needs a fill offset of 144 frames.
    static constexpr int64_t kMaxTrimPpm = 5000;
    static constexpr int64_t kFilterFrames = 24000;
    static constexpr int64_t kSpanFrames = 48000;

    // capacity_frames is only the first allocation.
    explicit AudioRing(size_t capacity_frames, size_t prime_frames = kTwoFields)
        : ring_(std::max<size_t>(capacity_frames, 1) * 2), capacity_(ring_.size() / 2),
          prime_(prime_frames) {}

    // The nominal ratio: the rate the guest mixes at over the rate the device plays at. Equal rates
    // read one frame per output frame.
    void set_rates(uint32_t mix_hz, uint32_t device_hz) {
        if (!mix_hz || !device_hz)
            return;
        nominal_ = (uint64_t(mix_hz) << 32) / device_hz;
        step_ = nominal_;
    }

    // Appends stereo frames. The ring grows when it is full, so nothing is dropped.
    void push(const int16_t *stereo, size_t frames) {
        if (!frames)
            return;
        if (count_ + frames > capacity_)
            grow(count_ + frames);
        for (size_t i = 0; i < frames; ++i) {
            ring_[write_ * 2] = stereo[i * 2];
            ring_[write_ * 2 + 1] = stereo[i * 2 + 1];
            write_ = (write_ + 1) % capacity_;
        }
        count_ += frames;
    }

    // Fills want frames. Frames the ring cannot give are silence. Returns the frames that came from
    // the ring.
    size_t pull(int16_t *dst, size_t want) {
        block_ = std::max(block_, want);
        const size_t target = prime_ + block_;
        if (priming_) {
            if (count_ < target) {
                std::memset(dst, 0, want * 4u);
                return 0;
            }
            priming_ = false;
            filtered_ = int64_t(target) << 16;
            trim_ppm_ = 0;
            step_ = nominal_;
            frac_ = 0;
        }
        // The trim follows the smoothed fill. The filter is slow, so the step changes by a hair per
        // pull.
        filtered_ +=
            ((int64_t(count_) << 16) - filtered_) * int64_t(want) / (int64_t(want) + kFilterFrames);
        const int64_t error = (filtered_ >> 16) - int64_t(target);
        trim_ppm_ = std::clamp<int64_t>(error * 1000000 / kSpanFrames, -kMaxTrimPpm, kMaxTrimPpm);
        step_ = uint64_t(int64_t(nominal_) + (int64_t(nominal_) * trim_ppm_) / 1000000);

        size_t made = 0;
        size_t used = 0; // whole frames the read position moved past
        while (made < want) {
            // An output frame blends frame used and used + 1 unless it sits exactly on the first.
            if (count_ - used < (frac_ ? 2u : 1u))
                break;
            const size_t a = (read_ + used) % capacity_;
            const size_t b = (a + 1) % capacity_;
            for (int ch = 0; ch < 2; ++ch) {
                const int32_t x = ring_[a * 2 + ch];
                const int32_t y = frac_ ? ring_[b * 2 + ch] : x;
                dst[made * 2 + ch] =
                    int16_t(x + int32_t(((int64_t(y) - x) * int64_t(frac_)) >> 32));
            }
            ++made;
            frac_ += step_;
            used += size_t(frac_ >> 32);
            frac_ &= 0xffffffffull;
        }
        if (made < want) {
            // A genuine gap: the ring ran dry. Play silence and build the buffer again.
            ++underruns_;
            priming_ = true;
            std::memset(dst + made * 2, 0, (want - made) * 4u);
            frac_ = 0;
            used = std::min(used, count_);
        }
        read_ = (read_ + used) % capacity_;
        count_ -= used;
        return made;
    }

    // Pause, flush or a new run: forget the audio and the trim and prime again.
    void clear() {
        read_ = write_ = count_ = 0;
        priming_ = true;
        frac_ = 0;
        filtered_ = 0;
        trim_ppm_ = 0;
        step_ = nominal_;
    }
    size_t count() const {
        return count_;
    }
    size_t capacity() const {
        return capacity_;
    }
    bool priming() const {
        return priming_;
    }
    // The fill the trim steers toward, in frames, and the trim now, in parts per million of the
    // nominal step.
    size_t target() const {
        return prime_ + block_;
    }
    int64_t trim_ppm() const {
        return trim_ppm_;
    }
    // Pulls that came up short and played silence inside the sound.
    uint64_t underruns() const {
        return underruns_;
    }

  private:
    void grow(size_t need) {
        size_t cap = capacity_;
        while (cap < need)
            cap *= 2;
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
    uint64_t nominal_ = 1ull << 32, step_ = 1ull << 32, frac_ = 0;
    int64_t filtered_ = 0; // Q16 smoothed fill in frames
    int64_t trim_ppm_ = 0;
};
} // namespace dfs::client
