// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#ifdef TS_WITH_SDL
#include <algorithm>
#include <atomic>
#include <shimmy/runtime/audio.h>

namespace dfs::sys {
static ShimmyAudio audio{};
static std::atomic<void (*)(int16_t *, size_t)> consume{nullptr};

static void SDLCALL fill_stream(void *, SDL_AudioStream *stream, int bytes, int) {
    auto fn = consume.load(std::memory_order_acquire);
    if (!fn)
        return;
    int16_t samples[2048];
    while (bytes > 0) {
        int frames = std::min(1024, (bytes + 3) / 4);
        fn(samples, frames);
        if (!SDL_PutAudioStreamData(stream, samples, frames * 4))
            break;
        bytes -= frames * 4;
    }
}

void audio_close() {
    shimmy_audio_close(&audio);
    consume.store(nullptr, std::memory_order_release);
}

bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    if (rate <= 0 || !pull)
        return false;
    audio_close();
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return false;
    consume.store(pull, std::memory_order_release);
    if (!shimmy_audio_open(&audio, {SDL_AUDIO_S16, 2, rate})) {
        consume.store(nullptr, std::memory_order_release);
        return false;
    }
    if (SDL_SetAudioStreamGetCallback(audio.stream, fill_stream, nullptr))
        return true;
    audio_close();
    return false;
}

void audio_event(const SDL_Event &event) {
    if (!consume.load(std::memory_order_acquire) || (event.type != SDL_EVENT_AUDIO_DEVICE_ADDED &&
                                                     event.type != SDL_EVENT_AUDIO_DEVICE_REMOVED))
        return;
    SDL_AudioStream *prev = audio.stream;
    if (shimmy_audio_event(&audio, &event) && audio.stream && audio.stream != prev)
        SDL_SetAudioStreamGetCallback(audio.stream, fill_stream, nullptr);
}
} // namespace dfs::sys
#endif
