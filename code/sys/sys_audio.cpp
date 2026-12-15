// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_public.h"
#ifdef TS_WITH_SDL
#include <SDL.h>
#include <cstdio>

namespace dfs::sys {
static SDL_AudioDeviceID device;
static void (*consume)(int16_t *, size_t);

bool audio_open(int rate, void (*pull)(int16_t *, size_t)) {
    if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
            std::fprintf(stderr, "audio: SDL_InitSubSystem(AUDIO) failed: %s\n", SDL_GetError());
            return false;
        }
    }
    SDL_AudioSpec want{}, have{};
    want.freq = rate;
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = 1024;
    consume = pull;
    want.callback = [](void *, Uint8 *stream, int len) {
        consume(reinterpret_cast<int16_t *>(stream), size_t(len) / 4);
    };
    SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev == 0) {
        std::fprintf(stderr, "audio: SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return false;
    }
    device = dev;
    SDL_PauseAudioDevice(dev, 0);
    std::fprintf(stderr, "audio: opened SDL2 device %u (%d Hz ch=%u samples=%u driver=%s)\n",
                 static_cast<unsigned>(dev), have.freq, static_cast<unsigned>(have.channels),
                 static_cast<unsigned>(have.samples), SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "unknown");
    return true;
}

void audio_close() {
    SDL_CloseAudioDevice(device);
    device = 0;
}
}
#elif !defined(_WIN32) && !defined(__ANDROID__)
namespace dfs::sys {
bool audio_open(int, void (*)(int16_t *, size_t)) { return false; }
void audio_close() {}
}
#endif
