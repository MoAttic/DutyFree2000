// SPDX-License-Identifier: GPL-3.0-or-later
// The window of a host without a GPU: the processor draws the picture, and the window system takes
// it from memory. No OpenGL context is made and no graphics driver is loaded.
#include "sys_report.h"
#include "sys_software.h"
#include "sys_video_host.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <stdexcept>
#include <string>

namespace dfs::sys {
namespace {
/** The bytes of a pixel of a finished picture. */
constexpr int kPixelBytes = 4;

/** Fails fast with a step name and the words of SDL. */
void require(bool ok, const char *step) {
    if (!ok) {
        throw std::runtime_error(std::string("The window failed to ") + step + ": " +
                                 SDL_GetError());
    }
}

/** Puts a picture into the window. A window that changed its size since the picture was asked for
 *  takes the part that fits, and the next picture has the new size. */
void put_picture(SDL_Window *window, std::span<const uint32_t> pixels, Size size) {
    SDL_Surface *surface = SDL_GetWindowSurface(window);
    require(surface != nullptr, "give its surface");
    require(SDL_ConvertPixels(std::min(size.w, surface->w), std::min(size.h, surface->h),
                              SDL_PIXELFORMAT_XBGR8888, pixels.data(), size.w * kPixelBytes,
                              surface->format, surface->pixels, surface->pitch),
            "take the picture");
    require(SDL_UpdateWindowSurface(window), "show the picture");
}
} // namespace

/** Opens a plain window. SDL would otherwise put its surface on a GPU. */
SDL_Window *open_video_window(Size size) {
    require(SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0"), "leave the GPU out");
    SDL_Window *window = create_video_window(size, false);
    require(window != nullptr, "open");
    return window;
}

/** Makes the software device, which puts each picture into the window. */
std::unique_ptr<PresentDevice> make_video_device(SDL_Window *window) {
    dfs_write_text(stderr, "video: asked=\"software\" gpu_timer=unavailable\n");
    return std::make_unique<SoftwareDevice>([window](std::span<const uint32_t> pixels, Size size) {
        put_picture(window, pixels, size);
    });
}

/** Reads the wait of the window surface. */
bool video_waits(SDL_Window *window) {
    int interval = 0;
    return SDL_GetWindowSurfaceVSync(window, &interval) && interval != 0;
}

/** Sets the wait of the window surface. Not every window system has one. */
bool video_set_wait(SDL_Window *window, bool enabled) {
    return SDL_SetWindowSurfaceVSync(window, enabled ? 1 : SDL_WINDOW_SURFACE_VSYNC_DISABLED);
}
} // namespace dfs::sys
