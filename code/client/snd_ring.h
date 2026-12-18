// SPDX-License-Identifier: GPL-3.0-or-later
// The host audio ring between the guest field clock, which pushes one field of frames at a time, and the device
// callback, which pulls small blocks on its own clock. The caller holds the lock.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dfs::client {
// The ring is a jitter buffer. It plays silence until it holds prime_frames plus the device's largest block, and it
// builds that buffer again after any gap, so late or bursty fields never become crackle in the middle of the sound.
class AudioRing {
public:
    // Two NTSC fields at 48 kHz, the most the guest clock may owe at once.
    static constexpr size_t kTwoFields = 1602;
    explicit AudioRing(size_t capacity_frames, size_t prime_frames = kTwoFields)
        : ring_(capacity_frames * 2), capacity_(capacity_frames), prime_(prime_frames) {}

    // Appends stereo frames. When full, the oldest frames are dropped so the ring never runs behind the game.
    void push(const int16_t *stereo, size_t frames) {
        if (!frames) return;
        if (frames >= capacity_) {
            stereo += (frames - capacity_) * 2;
            frames = capacity_;
            read_ = write_ = count_ = 0;
        } else if (count_ + frames > capacity_) {
            const size_t drop = count_ + frames - capacity_;
            read_ = (read_ + drop) % capacity_;
            count_ -= drop;
        }
        for (size_t i = 0; i < frames; ++i) {
            ring_[write_ * 2] = stereo[i * 2];
            ring_[write_ * 2 + 1] = stereo[i * 2 + 1];
            write_ = (write_ + 1) % capacity_;
        }
        count_ += frames;
    }

    // Fills want frames. Frames the ring cannot give are silence. Returns the frames that came from the ring.
    size_t pull(int16_t *dst, size_t want) {
        block_ = std::max(block_, want);
        if (priming_) {
            if (count_ < std::min(capacity_, prime_ + block_)) {
                std::memset(dst, 0, want * 4u);
                return 0;
            }
            priming_ = false;
        }
        size_t take = std::min(want, count_);
        if (take < want) {
            ++underruns_;
            priming_ = true;
        }
        for (size_t i = 0; i < take; ++i) {
            const size_t idx = (read_ + i) % capacity_;
            dst[i * 2] = ring_[idx * 2];
            dst[i * 2 + 1] = ring_[idx * 2 + 1];
        }
        if (take < want) std::memset(dst + take * 2, 0, (want - take) * 4u);
        read_ = (read_ + take) % capacity_;
        count_ -= take;
        return take;
    }

    void clear() {
        read_ = write_ = count_ = 0;
        priming_ = true;
    }
    size_t count() const { return count_; }
    bool priming() const { return priming_; }
    // Pulls that came up short and played silence inside the sound.
    uint64_t underruns() const { return underruns_; }

private:
    std::vector<int16_t> ring_;
    size_t capacity_, prime_;
    size_t block_ = 0;
    bool priming_ = true;
    size_t read_ = 0, write_ = 0, count_ = 0;
    uint64_t underruns_ = 0;
};
}  // namespace dfs::client
