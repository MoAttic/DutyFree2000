// SPDX-License-Identifier: GPL-3.0-or-later
// The buffers of the audio path: the ring between the audio thread and the device callback, the
// final limiter that sums the buses and the thread that reads music ahead.
#pragma once
#include "snd_clock.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace dfs::client {
/** The milliseconds a fade takes when the output ring runs dry and when it comes back. */
inline constexpr uint32_t kFadeMs = 5;

/**
 * The ring between the audio thread that renders and the device callback that pulls. The caller
 * holds the lock.
 *
 * The ring holds back the last fade frames it has. When a pull would reach into them the ring is
 * dry: it fades those frames out, plays silence until it holds a block and a fade again, and fades
 * back in. It grows to hold what the producer pushed, so nothing is dropped.
 */
class AudioRing {
  public:
    /** Builds a ring whose first allocation is capacity frames, at the rate the device plays. */
    AudioRing(size_t capacity_frames, uint32_t rate_hz)
        : ring_(std::max<size_t>(capacity_frames, 1) * 2), capacity_(ring_.size() / 2),
          fade_(std::max<size_t>(size_t{rate_hz} * kFadeMs / kMsPerSecond, 1)) {}

    /** Appends stereo frames. */
    void push(const int16_t *stereo, size_t frames) {
        if (count_ + frames > capacity_) {
            grow(count_ + frames);
        }
        for (size_t i = 0; i < frames; ++i) {
            const size_t at = (read_ + count_ + i) % capacity_;
            ring_[at * 2] = stereo[i * 2];
            ring_[at * 2 + 1] = stereo[i * 2 + 1];
        }
        count_ += frames;
    }

    /** Fills want frames and returns those that came from the ring. The rest is silence. */
    size_t pull(int16_t *dst, size_t want) {
        block_ = std::max(block_, want);
        if (state_ == State::kPlaying) {
            lowest_ = std::min(lowest_, count_);
            if (count_ < want + fade_) {
                run_dry();
            }
        } else if (state_ == State::kSilent && count_ >= want + fade_) {
            state_ = State::kPlaying;
            fade_in_ = fade_;
        }
        const size_t made = state_ == State::kSilent ? 0 : play(dst, want);
        std::fill(dst + made * 2, dst + want * 2, int16_t{0});
        count_silence(made, want);
        return made;
    }

    /** Forgets the audio and primes again. The counters stay. */
    void clear() {
        read_ = count_ = 0;
        state_ = State::kSilent;
        started_ = false;
        hole_ = 0;
    }
    /** Forgets the counters too. */
    void reset_counters() {
        underruns_ = silent_ = longest_ = hole_ = 0;
        lowest_ = SIZE_MAX;
    }
    /** The frames held now. */
    size_t count() const {
        return count_;
    }
    /** Forgets the largest block, so the next pulls size the ring for a device opened anew. */
    void retune() {
        block_ = 0;
    }
    /** The largest block the device asked for. */
    size_t block() const {
        return block_;
    }
    /** The frames of one fade. */
    size_t fade_frames() const {
        return fade_;
    }
    /** How often the ring ran dry. */
    uint64_t underruns() const {
        return underruns_;
    }
    /** The frames of silence the device played after the sound had started. */
    uint64_t silent_frames() const {
        return silent_;
    }
    /** The longest run of silent frames. */
    uint64_t longest_hole() const {
        return longest_;
    }
    /** The lowest fill a pull met while playing, zero before any. */
    size_t lowest_fill() const {
        return lowest_ == SIZE_MAX ? 0 : lowest_;
    }

  private:
    enum class State { kSilent, kPlaying, kFading };
    static constexpr uint32_t kMsPerSecond = 1000;

    /** Starts the fade out over the frames that are left, at most one fade. */
    void run_dry() {
        ++underruns_;
        state_ = State::kFading;
        fade_out_ = fade_out_length_ = std::min(count_, fade_);
        plain_ = count_ - fade_out_;
    }

    /** Plays frames from the ring, with the ramp of the fade in or out. */
    size_t play(int16_t *dst, size_t want) {
        size_t made = 0;
        const auto sounding = [&] { return state_ == State::kPlaying || plain_ + fade_out_ > 0; };
        while (made < want && sounding()) {
            const float level = next_level();
            for (size_t ch = 0; ch < 2; ++ch) {
                dst[made * 2 + ch] =
                    static_cast<int16_t>(static_cast<float>(ring_[read_ * 2 + ch]) * level);
            }
            read_ = (read_ + 1) % capacity_;
            --count_;
            ++made;
        }
        if (state_ == State::kFading && plain_ + fade_out_ == 0) {
            state_ = State::kSilent;
        }
        return made;
    }

    /** The level of the next frame: the frames ahead of a fade out stay as they are. */
    float next_level() {
        if (state_ == State::kFading && plain_ == 0) {
            --fade_out_;
            return static_cast<float>(fade_out_) / static_cast<float>(fade_out_length_);
        }
        plain_ -= plain_ > 0 ? 1 : 0;
        return ramp_in();
    }

    /** The level of the next frame of a fade in, one once it is over. */
    float ramp_in() {
        if (fade_in_ == 0) {
            return 1.0f;
        }
        --fade_in_;
        return static_cast<float>(fade_ - fade_in_) / static_cast<float>(fade_);
    }

    /** Counts the silent frames of a pull once the sound has started. */
    void count_silence(size_t made, size_t want) {
        started_ = started_ || made > 0;
        if (made > 0) {
            hole_ = 0;
        }
        if (!started_ || made == want) {
            return;
        }
        silent_ += want - made;
        hole_ += want - made;
        longest_ = std::max(longest_, hole_);
    }

    /** Doubles the storage until need frames fit and lays the frames out from the start. */
    void grow(size_t need) {
        size_t cap = capacity_;
        while (cap < need) {
            cap *= 2;
        }
        std::vector<int16_t> bigger(cap * 2);
        for (size_t i = 0; i < count_; ++i) {
            const size_t at = (read_ + i) % capacity_;
            bigger[i * 2] = ring_[at * 2];
            bigger[i * 2 + 1] = ring_[at * 2 + 1];
        }
        ring_.swap(bigger);
        capacity_ = cap;
        read_ = 0;
    }

    std::vector<int16_t> ring_;
    size_t capacity_;
    size_t fade_;
    size_t read_ = 0, count_ = 0, block_ = 0;
    State state_ = State::kSilent;
    bool started_ = false;
    size_t fade_in_ = 0, fade_out_ = 0, fade_out_length_ = 0, plain_ = 0;
    uint64_t underruns_ = 0, silent_ = 0, hole_ = 0, longest_ = 0;
    size_t lowest_ = SIZE_MAX;
};

/** The level each bus keeps before the sum, which is 6 dB of headroom. */
inline constexpr float kBusHeadroom = 0.5f;
/** The loudest samples 16 bit output holds. */
inline constexpr float kFullScaleHigh = 32767.0f, kFullScaleLow = -32768.0f;
/** The level the limiter holds the sum under, -0.3 dBFS, so a later encode has room. */
inline constexpr float kCeiling = 31655.0f;
/** The frames at the mix rate that a lowered gain stays after the last peak that needed it, 20 ms.
 *  A steady wave from 25 Hz up meets its next peak inside it, so its shape does not move. */
inline constexpr uint32_t kHoldFrames = 960;
/** The share of the lost gain won back each frame after the hold, a time constant of 100 ms. */
inline constexpr float kRelease = 1.0f / 4800.0f;
/** A gain this close to one is one, so quiet sound is bit exact again. */
inline constexpr float kUnityGap = 0.001f;

/** One stereo pair of levels in the units of 16 bit samples. */
struct StereoLevel {
    float left = 0.0f;
    float right = 0.0f;
};

/** What the final stage met and did. */
struct MixMeter {
    /** Samples of one bus that stood past full scale after its headroom, per channel. */
    std::array<std::array<uint64_t, 2>, kBusCount> bus_clipped{};
    /** Output samples that reached full scale, per channel. The limiter holds this at zero. */
    std::array<uint64_t, 2> mix_clipped{};
    /** Samples of the sum past the ceiling, which the limiter turned down. */
    uint64_t limiter_touches = 0;
    /** The loudest sample of the sum before the limiter. */
    float sum_peak = 0.0f;
};

/** True for a level past what 16 bit output holds. */
inline bool past_full_scale(float level) {
    return level > kFullScaleHigh || level < kFullScaleLow;
}

/**
 * The final stage: cuts every bus by its headroom and sums them. A sum past the ceiling turns the
 * gain of both channels down at once, so the wave keeps its shape and is not cut flat. The gain
 * holds, then comes back slowly.
 */
class Limiter {
  public:
    /** Writes one stereo frame and counts into the meter. */
    void frame(std::span<const StereoLevel, kBusCount> buses, int16_t *out, MixMeter &meter) {
        std::array<float, 2> sum{};
        for (size_t bus = 0; bus < kBusCount; ++bus) {
            const std::array<float, 2> level = {buses[bus].left * kBusHeadroom,
                                                buses[bus].right * kBusHeadroom};
            for (size_t ch = 0; ch < 2; ++ch) {
                meter.bus_clipped[bus][ch] += past_full_scale(level[ch]) ? 1u : 0u;
                sum[ch] += level[ch];
            }
        }
        const float peak = std::max(std::fabs(sum[0]), std::fabs(sum[1]));
        meter.sum_peak = std::max(meter.sum_peak, peak);
        follow(peak);
        for (size_t ch = 0; ch < 2; ++ch) {
            meter.limiter_touches += std::fabs(sum[ch]) > kCeiling ? 1u : 0u;
            const float held = sum[ch] * gain_;
            out[ch] = static_cast<int16_t>(held < 0.0f ? held - 0.5f : held + 0.5f);
            meter.mix_clipped[ch] += out[ch] >= INT16_MAX || out[ch] <= INT16_MIN ? 1u : 0u;
        }
    }

  private:
    /** Moves the gain for a frame whose louder channel stands at peak. */
    void follow(float peak) {
        const float need = peak > kCeiling ? kCeiling / peak : 1.0f;
        if (need < 1.0f && need <= gain_) {
            gain_ = need;
            hold_ = kHoldFrames;
        } else if (hold_ > 0) {
            --hold_;
        } else {
            gain_ = std::min(need, gain_ + (1.0f - gain_) * kRelease);
            gain_ = need == 1.0f && 1.0f - gain_ < kUnityGap ? 1.0f : gain_;
        }
    }

    float gain_ = 1.0f;
    uint32_t hold_ = 0;
};

/**
 * A thread that keeps decoded music ahead of the mixer. A source appends stereo samples each time
 * it is asked and returns false at its end.
 */
class ReadAhead {
  public:
    /** Appends the next stereo samples of a track. False when no more follow. */
    using Source = std::function<bool(std::vector<int16_t> &)>;

    /** Keeps at least ahead frames buffered while the source has more. */
    explicit ReadAhead(size_t ahead_frames) : ahead_(ahead_frames) {}
    ReadAhead(const ReadAhead &) = delete;
    ReadAhead &operator=(const ReadAhead &) = delete;
    /** Ends the thread. */
    ~ReadAhead() {
        stop();
    }

    /** Drops what is buffered and reads the new source. An empty source reads nothing. */
    void open(Source source) {
        const std::lock_guard<std::mutex> lock(mutex_);
        source_ = source ? std::make_shared<Source>(std::move(source)) : nullptr;
        pcm_.clear();
        head_ = 0;
        ++generation_;
        ended_ = !source_;
        if (source_ && !thread_.joinable()) {
            stopping_ = false;
            thread_ = std::thread([this] { run(); });
        }
        changed_.notify_all();
    }

    /** Takes up to frames stereo frames. With wait set it first waits until they are all there or
     *  the source has ended. */
    size_t read(int16_t *dst, size_t frames, bool wait) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (wait) {
            changed_.wait(lock, [&] { return ended_ || held() >= frames; });
        }
        const size_t take = std::min(frames, held());
        std::copy_n(pcm_.begin() + static_cast<std::ptrdiff_t>(head_), take * 2, dst);
        head_ += take * 2;
        if (head_ > pcm_.size() / 2) {
            pcm_.erase(pcm_.begin(), pcm_.begin() + static_cast<std::ptrdiff_t>(head_));
            head_ = 0;
        }
        changed_.notify_all();
        return take;
    }

    /** The frames buffered now. */
    size_t buffered() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return held();
    }

    /** Ends the thread and drops the source. */
    void stop() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            changed_.notify_all();
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        open({});
    }

  private:
    /** The frames buffered. The caller holds the lock. */
    size_t held() const {
        return (pcm_.size() - head_) / 2;
    }

    /** Asks the source for more whenever the buffer holds less than it should. */
    void run() {
        std::unique_lock<std::mutex> lock(mutex_);
        std::vector<int16_t> chunk;
        for (;;) {
            changed_.wait(lock, [&] {
                if (stopping_) {
                    return true;
                }
                return !ended_ && held() < ahead_;
            });
            if (stopping_) {
                return;
            }
            const std::shared_ptr<Source> source = source_;
            const uint64_t generation = generation_;
            lock.unlock();
            chunk.clear();
            const bool more = (*source)(chunk);
            lock.lock();
            if (generation == generation_) {
                pcm_.insert(pcm_.end(), chunk.begin(), chunk.end());
                ended_ = !more;
                changed_.notify_all();
            }
        }
    }

    size_t ahead_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::shared_ptr<Source> source_;
    std::vector<int16_t> pcm_;
    size_t head_ = 0;
    uint64_t generation_ = 0;
    bool ended_ = true;
    bool stopping_ = false;
    std::thread thread_;
};
} // namespace dfs::client
