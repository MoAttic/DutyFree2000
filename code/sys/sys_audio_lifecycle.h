// SPDX-License-Identifier: GPL-3.0-or-later
/** The open, suspend, resume and close rules of a host audio stream, apart from any device. */
#pragma once
#include <cstddef>
#include <cstdint>

namespace dfs::sys {
/** The function a host audio callback calls to fetch stereo 16 bit frames. */
using AudioPull = void (*)(int16_t *, size_t);

/** The polls between two tries to start a stream that would not start, about a second of ticks. */
inline constexpr int kRetryPolls = 60;

/** Tracks one audio stream across open, suspend, resume, loss and close. The request to play stays
 *  from open to close, whether a stream lives or not. The caller serializes control operations. The
 *  backend borrows consume from start until stop has drained the stream's callbacks. */
template <class Backend> class AudioLifecycle {
    using Stream = typename Backend::Stream;
    Stream *stream = nullptr;
    AudioPull consume = nullptr;
    int audio_rate = 0;
    int polls_left = 0;
    bool active = false;
    bool suspended = false;

    /** Stops the stream if there is one. */
    void release() {
        if (stream) {
            Backend::stop(stream);
        }
        stream = nullptr;
    }

    /** Starts a stream, and false when the device would not. Then the polls try again. */
    bool start() {
        stream = Backend::start(audio_rate, &consume);
        polls_left = stream ? 0 : kRetryPolls;
        return stream != nullptr;
    }

  public:
    /** Asks for audio at a rate fed by pull, and false when it is asked for already or when no
     *  stream starts yet. */
    bool open(int rate, AudioPull pull) {
        if (!pull || active) {
            return false;
        }
        audio_rate = rate;
        consume = pull;
        active = true;
        return suspended || start();
    }

    /** Stops the stream but keeps the open request so resume can start it again. */
    void suspend() {
        suspended = true;
        release();
    }

    /** Starts the stream again after a suspend, and false when the device would not start. */
    bool resume() {
        suspended = false;
        return !active || stream || start();
    }

    /** Opens the stream anew, so the backend takes changed settings, and also tries one that did
     *  not start before. A suspended or closed one stays stopped. False when it would not start,
     *  and then none runs. */
    bool restart() {
        if (!active || suspended) {
            return true;
        }
        release();
        return start();
    }

    /** Replaces the stream when it is the lost one, and tries again now and then while none runs.
     *  True while a stream runs. */
    bool poll(const Stream *lost) {
        if (!active || suspended) {
            return false;
        }
        if (lost && lost == stream) {
            release();
            return start();
        }
        if (stream) {
            return true;
        }
        if (polls_left > 0) {
            --polls_left;
            return false;
        }
        return start();
    }

    /** Stops the stream and forgets the open request. */
    void close() {
        release();
        active = suspended = false;
        consume = nullptr;
        audio_rate = polls_left = 0;
    }
};
} // namespace dfs::sys
