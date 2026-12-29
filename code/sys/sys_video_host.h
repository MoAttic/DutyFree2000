// SPDX-License-Identifier: GPL-3.0-or-later
/** What draws into the SDL window. A build has one of two: OpenGL on a GPU
 *  (sys_video_opengl.cpp) or the processor alone (sys_video_software.cpp), as DF_VIDEO of the build
 *  says. Neither stands in for the other. */
#pragma once
#include "sys_presenter.h"
#include "sys_public.h"
#include <memory>

struct SDL_Window;

namespace dfs::sys {
/** Creates the window of the game, null when SDL refuses. */
SDL_Window *create_video_window(Size size, bool opengl);
/** Opens a window that the device can draw into. Fails fast with the reason. */
SDL_Window *open_video_window(Size size);
/** Makes the device of the window, on the presenter thread. */
std::unique_ptr<PresentDevice> make_video_device(SDL_Window *window);
/** Says whether a show waits for the display. Presenter thread only. */
bool video_waits(SDL_Window *window);
/** Makes a show wait for the display, or not. False when the host cannot. Presenter thread only. */
bool video_set_wait(SDL_Window *window, bool enabled);
} // namespace dfs::sys
