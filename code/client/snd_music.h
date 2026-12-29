// SPDX-License-Identifier: GPL-3.0-or-later
// The STREAM .MSC music as the audio thread plays it: the whole track decoded on its own thread,
// resampled from 44.1 kHz to the mix rate and played by the MoTech music transport. That keeps at
// most one track current, fades on every change and loops the song at one exact frame.
#pragma once
#include "snd_public.h"
#include "snd_ring.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "sys/sys_report.h"
#include "sys/sys_threads.h"

// The MoTech headers carry no linkage marker of their own.
extern "C" {
#include <motech/music.h>
}

namespace dfs::client {
/** The mix is stereo. */
inline constexpr size_t kChannels = 2;
inline constexpr uint32_t kStreamRateHz = 44100;
inline constexpr uint32_t kRateDivisor = std::gcd(kStreamRateHz, kAudioRateHz);
/** Source frames per output frame as a fraction in lowest terms. */
inline constexpr uint32_t kResampleNum = kStreamRateHz / kRateDivisor;
inline constexpr uint32_t kResampleDen = kAudioRateHz / kRateDivisor;
inline constexpr uint32_t kStreamChunkPairBytes = 0x10000u;
inline constexpr uint32_t kDiscSectorBytes = 2048u;
inline constexpr uint32_t kStreamSectorsPerPair = kStreamChunkPairBytes / kDiscSectorBytes;
/** The decoder keeps two past samples for each channel. */
inline constexpr size_t kHistoryPerChannel = 2;

/** The bytes of each half of the stream pair at an offset, zero when too few are left. */
inline uint32_t pair_half_at(uint32_t size, uint32_t off) {
    constexpr uint32_t block_mask = ~(kAdpcmBlockBytes - 1u);
    if (off >= size) {
        return 0;
    }
    const uint32_t avail = std::min<uint32_t>(kStreamChunkPairBytes, size - off);
    return (avail / 2u) & block_mask;
}

/** The source frames of a whole track, which loops after them. */
inline uint64_t track_frames(uint32_t size) {
    uint64_t total = 0;
    uint32_t off = 0;
    for (uint32_t half = pair_half_at(size, off); half != 0; half = pair_half_at(size, off)) {
        total += uint64_t{half / kAdpcmBlockBytes} * kAdpcmSamples;
        off += half * 2u;
    }
    return total;
}

/** Decodes a .MSC track, one left and right pair of chunks at a time. */
class MscDecoder {
  public:
    MscDecoder(AudioDisc disc, uint32_t lsn, uint32_t size)
        : disc_(disc), lsn_(lsn), size_(size), pair_(kStreamChunkPairBytes) {}

    /** The whole track as interleaved stereo. Empty when the disc cannot be read or stop answers
     *  true before the end. */
    std::vector<int16_t> decode(const std::function<bool()> &stop) {
        std::vector<int16_t> out;
        out.reserve(static_cast<size_t>(track_frames(size_) * kChannels));
        uint32_t off = 0;
        for (uint32_t half = pair_half_at(size_, off); half != 0; half = pair_half_at(size_, off)) {
            if (stop() || !read_pair(off, half)) {
                return {};
            }
            decode_pair(half, out);
            off += half * 2u;
        }
        return out;
    }

  private:
    /** Reads the pair at an offset from the disc. */
    bool read_pair(uint32_t off, uint32_t half) {
        const uint32_t need = (half * 2u + kDiscSectorBytes - 1u) / kDiscSectorBytes;
        const uint32_t count = std::min(need, kStreamSectorsPerPair);
        return disc_.read != nullptr &&
               disc_.read(lsn_ + off / kDiscSectorBytes, count, pair_.data()) == count;
    }

    /** Decodes every left and right block of the pair in the buffer. */
    void decode_pair(uint32_t half, std::vector<int16_t> &out) {
        std::array<int16_t, kAdpcmSamples> left{}, right{};
        for (uint32_t off = 0; off < half; off += kAdpcmBlockBytes) {
            audio_decode_adpcm_block(pair_.data() + off, left.data(), left_hist_[0], left_hist_[1]);
            audio_decode_adpcm_block(pair_.data() + half + off, right.data(), right_hist_[0],
                                     right_hist_[1]);
            for (size_t i = 0; i < kAdpcmSamples; ++i) {
                out.push_back(left[i]);
                out.push_back(right[i]);
            }
        }
    }

    AudioDisc disc_;
    uint32_t lsn_, size_;
    std::array<int32_t, kHistoryPerChannel> left_hist_{}, right_hist_{};
    std::vector<uint8_t> pair_;
};

/** A looping track at the mix rate, blended linearly from its 44.1 kHz samples. Its last frame
 *  blends toward its first, so the loop has no seam. */
inline std::vector<int16_t> to_mix_rate(std::span<const int16_t> source) {
    const uint64_t count = source.size() / kChannels;
    const uint64_t frames = count * kResampleDen / kResampleNum;
    std::vector<int16_t> out(static_cast<size_t>(frames * kChannels));
    for (uint64_t i = 0; i < frames; ++i) {
        const uint64_t at = i * kResampleNum;
        const uint64_t from = at / kResampleDen;
        const uint64_t to = from + 1 == count ? 0 : from + 1;
        const float part = static_cast<float>(at % kResampleDen) / static_cast<float>(kResampleDen);
        for (size_t ch = 0; ch < kChannels; ++ch) {
            const auto prev =
                static_cast<float>(source[static_cast<size_t>(from * kChannels) + ch]);
            const auto next = static_cast<float>(source[static_cast<size_t>(to * kChannels) + ch]);
            out[static_cast<size_t>(i * kChannels) + ch] =
                static_cast<int16_t>(std::lround(prev + (next - prev) * part));
        }
    }
    return out;
}

/** One decoded track and the frame of its loop where it starts. */
struct Song {
    std::vector<int16_t> samples;
    MoTechPcm pcm{};
    size_t start = 0;

    /** The whole song as one loop. */
    MoTechMusicTrack track() const {
        return {.pcm = &pcm,
                .loop_start = 0,
                .loop_end = pcm.frames,
                .loop = true,
                .source = nullptr,
                .start_frame = start};
    }
};

/** Which track to decode and the output frames into its loop where it starts. */
struct SongRequest {
    AudioDisc disc{};
    uint32_t lsn = 0;
    uint32_t size = 0;
    uint64_t start = 0;
};

/** Decodes a request. Null when the track cannot be read or stop answers true. Throws when the
 *  memory for it is not there. */
inline std::unique_ptr<Song> load_song(const SongRequest &request,
                                       const std::function<bool()> &stop) {
    MscDecoder decoder(request.disc, request.lsn, request.size);
    auto song = std::make_unique<Song>();
    song->samples = to_mix_rate(decoder.decode(stop));
    const size_t frames = song->samples.size() / kChannels;
    if (frames == 0) {
        return nullptr;
    }
    song->start = static_cast<size_t>(request.start % frames);
    song->pcm = {song->samples.data(), frames, kChannels, kAudioRateHz};
    return song;
}

/** A thread that decodes the newest request. A later one drops what was not taken yet. */
class SongLoader {
  public:
    SongLoader() = default;
    SongLoader(const SongLoader &) = delete;
    SongLoader &operator=(const SongLoader &) = delete;
    /** Ends the thread. */
    ~SongLoader() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            ++generation_;
        }
        changed_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    /** Asks for a track and starts the thread on first use. */
    void request(const SongRequest &request) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            wanted_ = request;
            ready_.reset();
            ++generation_;
            if (!thread_.joinable()) {
                thread_ = std::thread([this] { run(); });
            }
        }
        changed_.notify_all();
    }

    /** Drops the request and what it loaded. */
    void cancel() {
        const std::lock_guard<std::mutex> lock(mutex_);
        wanted_.reset();
        ready_.reset();
        ++generation_;
    }

    /** The answer to the last request, null when its track cannot be read. Nothing while it loads,
     *  unless wait is set. */
    std::optional<std::unique_ptr<Song>> take(bool wait) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (wait) {
            changed_.wait(lock, [this] { return ready_.has_value(); });
        }
        return std::exchange(ready_, std::nullopt);
    }

  private:
    /** Loads a request. An error is an answer without a song, so it never ends the game. */
    std::unique_ptr<Song> load(const SongRequest &request, uint64_t generation) {
        try {
            return load_song(request, [this, generation] { return generation_ != generation; });
        } catch (const std::exception &) {
            return nullptr;
        }
    }

    /** Loads each request and keeps the answer only while no newer one came. */
    void run() {
        const dfs::sys::ThreadRole role(dfs::sys::kMusicRole);
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            changed_.wait(lock, [this] { return stopping_ || wanted_.has_value(); });
            if (stopping_) {
                return;
            }
            const std::optional<SongRequest> next = std::exchange(wanted_, std::nullopt);
            if (!next) {
                continue;
            }
            const SongRequest &request = *next;
            const uint64_t generation = generation_;
            lock.unlock();
            std::unique_ptr<Song> song = load(request, generation);
            lock.lock();
            if (generation == generation_) {
                ready_ = std::move(song);
                changed_.notify_all();
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::thread thread_;
    std::optional<SongRequest> wanted_;
    std::optional<std::unique_ptr<Song>> ready_;
    std::atomic<uint64_t> generation_ = 0;
    bool stopping_ = false;
};

/** The music as the audio thread plays it: the loader and the MoTech transport. */
class Music {
  public:
    /** Starts silent. Throws when MoTech refuses the mix rate. */
    Music() {
        accepted(motech_music_init(&transport_, kAudioRateHz));
    }

    /** Asks for a track from the place that many output frames into it. The one that plays goes on
     *  until the new one is loaded, then fades out under it. */
    void open(const AudioDisc &disc, uint32_t lsn, uint32_t size, uint64_t frames) {
        frames_ = frames;
        loading_ = size >= kStreamMinBytes;
        if (loading_) {
            loader_.request({disc, lsn, size, frames});
        } else {
            loader_.cancel();
            stop();
        }
    }

    /** The output frames played since the start of the track. */
    uint64_t frames() const {
        return frames_;
    }

    /** Renders one output frame under the stream state of the guest. With wait set it waits for
     *  the loader, else the track starts once it is there. */
    StereoLevel frame(unsigned state, const StereoLevel &gain, bool wait) {
        follow(state, wait);
        if (!motech_music_active(&transport_)) {
            forget_unused();
            return {};
        }
        const size_t before = motech_music_position(&transport_);
        std::array<int32_t, kChannels> sum{};
        accepted(motech_music_mix(&transport_, sum.data(), 1, 1.0f));
        if (!loading_ && motech_music_position(&transport_) != before) {
            ++frames_;
        }
        forget_unused();
        return {static_cast<float>(sum[0]) * gain.left, static_cast<float>(sum[1]) * gain.right};
    }

  private:
    /** Passes on a MoTech result, and throws when it is a refusal. */
    static void accepted(int status) {
        if (status < 0) {
            throw std::logic_error("The music transport refused a call");
        }
    }

    /** Stops, holds or plays as the guest asks, and takes up a loaded track once it may sound. */
    void follow(unsigned state, bool wait) {
        if (state == kStreamStopped) {
            stop();
            return;
        }
        const bool held = state == kStreamPaused;
        accepted(motech_music_hold(&transport_, held));
        if (held || !loading_) {
            return;
        }
        if (auto loaded = loader_.take(wait)) {
            loading_ = false;
            start(std::move(*loaded));
        }
    }

    /** Replaces the current track with the loaded one. */
    void start(std::unique_ptr<Song> song) {
        if (!song) {
            dfs_write_text(stderr, "audio: cannot load the music track, so it stays silent\n");
            stop();
            return;
        }
        // Kept first, since the transport borrows the samples from the moment it plays them.
        songs_.push_back(std::move(song));
        const MoTechMusicTrack track = songs_.back()->track();
        accepted(motech_music_play(&transport_, &track, 0));
    }

    /** Fades the current track out. A held one is silent already, so it ends at once. */
    void stop() {
        accepted(motech_music_stop(&transport_, 0));
    }

    /** Frees the songs the transport no longer borrows. */
    void forget_unused() {
        std::erase_if(songs_, [this](const std::unique_ptr<Song> &song) {
            return !motech_music_uses(&transport_, &song->pcm);
        });
    }

    MoTechMusic transport_{};
    std::vector<std::unique_ptr<Song>> songs_;
    SongLoader loader_;
    uint64_t frames_ = 0;
    bool loading_ = false;
};
} // namespace dfs::client
