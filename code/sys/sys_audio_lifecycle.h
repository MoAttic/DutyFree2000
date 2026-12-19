// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

namespace dfs::sys {
using AudioPull = void (*)(int16_t *, size_t);

// The caller serializes control operations. The backend borrows consume
// from start until stop has drained the stream's callbacks.
template <class Backend> class AudioLifecycle {
    typename Backend::Stream *stream = nullptr;
    AudioPull consume = nullptr;
    int audio_rate = 0;
    bool active = false;
    bool suspended = false;

    void release() {
        if (stream)
            Backend::stop(stream);
        stream = nullptr;
    }

  public:
    bool open(int rate, AudioPull pull) {
        if (!pull || active)
            return false;
        audio_rate = rate;
        consume = pull;
        active = true;
        if (suspended || resume())
            return true;
        close();
        return false;
    }

    void suspend() {
        suspended = true;
        release();
    }

    bool resume() {
        suspended = false;
        if (!active || stream || !consume)
            return true;
        stream = Backend::start(audio_rate, &consume);
        return stream != nullptr;
    }

    void close() {
        release();
        active = suspended = false;
        consume = nullptr;
        audio_rate = 0;
    }
};
} // namespace dfs::sys
