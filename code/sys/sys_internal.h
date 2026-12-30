// SPDX-License-Identifier: GPL-3.0-or-later
/** Declarations the files of the SDL host share and the rest of the program never sees. */
#pragma once
#ifdef TS_WITH_SDL
extern "C" {
#include <shimmy/runtime.h>
}

namespace dfs::sys {
/** Lets the audio side follow a device being added or removed. The event pump calls it for every
 *  event. */
void audio_event(const SDL_Event &event);
} // namespace dfs::sys
#endif
