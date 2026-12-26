// SPDX-License-Identifier: GPL-3.0-or-later
/** The open, suspend, resume and close rules of a host audio stream, apart from any device. */
#pragma once
#include <cstddef>
#include <cstdint>

namespace dfs::sys {
/** The function a host audio callback calls to fetch stereo 16 bit frames. */
using AudioPull = void (*)(int16_t *, size_t);

/** Tracks one audio stream across open, suspend, resume and close. The caller serializes control
 *  operations. The backend borrows consume from start until stop has drained the stream's
 *  callbacks. */
template <class Backend> class AudioLifecycle {
    typename Backend::Stream *stream = nullptr;
    AudioPull consume = nullptr;
    int audio_rate = 0;
    bool active = false;
    bool suspended = false;

    /** Stops the stream if there is one. */
    void release() {
        if (stream) {
            Backend::stop(stream);
        }
        stream = nullptr;
    }

  public:
    /** Starts audio at a rate fed by pull, and false when it is already open or cannot start. */
    bool open(int rate, AudioPull pull) {
        if (!pull || active) {
            return false;
        }
        audio_rate = rate;
        consume = pull;
        active = true;
        if (suspended || resume()) {
            return true;
        }
        close();
        return false;
    }

    /** Stops the stream but keeps the open request so resume can start it again. */
    void suspend() {
        suspended = true;
        release();
    }

    /** Starts the stream again after a suspend, and false when the device would not start. */
    bool resume() {
        suspended = false;
        if (!active || stream || !consume) {
            return true;
        }
        stream = Backend::start(audio_rate, &consume);
        return stream != nullptr;
    }

    /** Opens a running stream anew, so the backend takes changed settings. A stopped stream stays
     *  stopped. False when it would not start, and then none runs. */
    bool restart() {
        if (!stream) {
            return true;
        }
        release();
        stream = Backend::start(audio_rate, &consume);
        return stream != nullptr;
    }

    /** Stops the stream and forgets the open request. */
    void close() {
        release();
        active = suspended = false;
        consume = nullptr;
        audio_rate = 0;
    }
};
} // namespace dfs::sys
