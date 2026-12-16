// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#ifdef TS_WITH_SDL
#include <shimmy/runtime/audio.h>
#include <algorithm>

namespace dfs::sys {
static ShimmyAudio audio{};
static void (*consume)(int16_t *, size_t);

static void SDLCALL fill_stream(void *, SDL_AudioStream *stream, int bytes, int) {
    int16_t samples[2048];
    while (bytes > 0) {
        int frames = std::min(1024, (bytes + 3) / 4);
        consume(samples, frames);
        if (!SDL_PutAudioStreamData(stream, samples, frames * 4)) break;
        bytes -= frames * 4;
    }
}

void audio_close() {
    shimmy_audio_close(&audio);
    consume = nullptr;
}

bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO) || !shimmy_audio_open(&audio, {SDL_AUDIO_S16, 2, rate}))
        return false;
    consume = pull;
    if (SDL_SetAudioStreamGetCallback(audio.stream, fill_stream, nullptr)) return true;
    audio_close();
    return false;
}

void audio_event(const SDL_Event &event) {
    if (!consume || (event.type != SDL_EVENT_AUDIO_DEVICE_ADDED &&
                     event.type != SDL_EVENT_AUDIO_DEVICE_REMOVED)) return;
    if (shimmy_audio_event(&audio, &event))
        SDL_SetAudioStreamGetCallback(audio.stream, fill_stream, nullptr);
}
}
#endif
