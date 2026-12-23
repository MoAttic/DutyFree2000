// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_internal.h"
#include "sys_public.h"
#ifdef TS_WITH_SDL
#include <algorithm>
#include <atomic>
#include <shimmy/runtime/audio.h>

namespace dfs::sys {
namespace {
/** Stereo 16 bit frames take this many bytes each. */
constexpr int kBytesPerFrame = 4;
/** The most frames one pull fills, which sizes the stack buffer. */
constexpr int kPullFrames = 1024;
constexpr int kChannels = 2;

ShimmyAudio audio{};
std::atomic<void (*)(int16_t *, size_t)> consume{nullptr};

/** Feeds the SDL stream from the pull function in chunks until the request is met. */
void SDLCALL fill_stream(void *, SDL_AudioStream *stream, int bytes, int) {
    auto fn = consume.load(std::memory_order_acquire);
    if (!fn) {
        return;
    }
    int16_t samples[kPullFrames * kChannels];
    while (bytes > 0) {
        const int frames = std::min(kPullFrames, (bytes + kBytesPerFrame - 1) / kBytesPerFrame);
        fn(samples, static_cast<size_t>(frames));
        if (!SDL_PutAudioStreamData(stream, samples, frames * kBytesPerFrame)) {
            break;
        }
        bytes -= frames * kBytesPerFrame;
    }
}
} // namespace

/** Closes the stream and drops the pull function so no callback runs after it returns. */
void audio_close() {
    shimmy_audio_close(&audio);
    consume.store(nullptr, std::memory_order_release);
}

/** Opens the default device at a rate with the pull function, and false when it cannot. */
bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    if (rate <= 0 || !pull) {
        return false;
    }
    audio_close();
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        return false;
    }
    consume.store(pull, std::memory_order_release);
    if (!shimmy_audio_open(&audio, {SDL_AUDIO_S16, kChannels, rate})) {
        consume.store(nullptr, std::memory_order_release);
        return false;
    }
    if (SDL_SetAudioStreamGetCallback(audio.stream, fill_stream, nullptr)) {
        return true;
    }
    audio_close();
    return false;
}

/** Follows a device change by moving the pull callback to the new stream. */
void audio_event(const SDL_Event &event) {
    if (!consume.load(std::memory_order_acquire) ||
        (event.type != SDL_EVENT_AUDIO_DEVICE_ADDED &&
         event.type != SDL_EVENT_AUDIO_DEVICE_REMOVED)) {
        return;
    }
    SDL_AudioStream *prev = audio.stream;
    if (shimmy_audio_event(&audio, &event) && audio.stream && audio.stream != prev) {
        SDL_SetAudioStreamGetCallback(audio.stream, fill_stream, nullptr);
    }
}
} // namespace dfs::sys
#endif
