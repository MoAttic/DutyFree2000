// SPDX-License-Identifier: GPL-3.0-or-later
// The window of a host without a GPU against a faked SDL: the hint that keeps SDL off the GPU, a
// window without OpenGL, the copy of each picture and the wait for the display. No SDL library,
// window or driver.
#include "dfs_check.h"
#include "sys/sys_software.h"
#include "sys/sys_video_host.h"
#include <SDL3/SDL.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
/** The faked window system and what was asked of it. */
struct FakeSdl {
    std::string hint;
    bool opengl = true, no_window = false, no_surface = false;
    int interval = 0, updates = 0;
    int copied_w = 0, copied_h = 0, from_pitch = 0;
    SDL_PixelFormat from = SDL_PIXELFORMAT_UNKNOWN;
    std::vector<uint32_t> pixels = std::vector<uint32_t>(6);
    SDL_Surface surface{};
};
FakeSdl g_sdl;
int g_window_tag = 0;

SDL_Window *window() {
    return reinterpret_cast<SDL_Window *>(&g_window_tag);
}
} // namespace

// The clock and the processor check of sys_core.cpp, which would pull in the SDL clock.
namespace dfs::sys {
uint64_t monotonic_ns() {
    static uint64_t now = 0;
    return now += 1000;
}
bool processor_ready() {
    return true;
}
SDL_Window *create_video_window(Size, bool opengl) {
    g_sdl.opengl = opengl;
    return g_sdl.no_window ? nullptr : window();
}
} // namespace dfs::sys

const char *SDL_GetError() {
    return "refused";
}
bool SDL_SetHint(const char *name, const char *value) {
    g_sdl.hint = std::string(name) + "=" + value;
    return true;
}
SDL_Surface *SDL_GetWindowSurface(SDL_Window *) {
    g_sdl.surface.w = 3;
    g_sdl.surface.h = 2;
    g_sdl.surface.pitch = 12;
    g_sdl.surface.format = SDL_PIXELFORMAT_XRGB8888;
    g_sdl.surface.pixels = g_sdl.pixels.data();
    return g_sdl.no_surface ? nullptr : &g_sdl.surface;
}
bool SDL_ConvertPixels(int width, int height, SDL_PixelFormat from, const void *, int from_pitch,
                       SDL_PixelFormat to, void *out, int) {
    CHECK(to == SDL_PIXELFORMAT_XRGB8888 && out == g_sdl.pixels.data());
    g_sdl.copied_w = width;
    g_sdl.copied_h = height;
    g_sdl.from = from;
    g_sdl.from_pitch = from_pitch;
    return true;
}
bool SDL_UpdateWindowSurface(SDL_Window *) {
    ++g_sdl.updates;
    return true;
}
bool SDL_GetWindowSurfaceVSync(SDL_Window *, int *interval) {
    *interval = g_sdl.interval;
    return true;
}
bool SDL_SetWindowSurfaceVSync(SDL_Window *, int interval) {
    g_sdl.interval = interval;
    return interval <= 1;
}

namespace {
using namespace dfs;

/** What a call threw, empty when it threw nothing. */
template <class Call> std::string thrown(Call &&call) {
    try {
        call();
    } catch (const std::runtime_error &error) {
        return error.what();
    }
    return {};
}

void the_window_stays_off_the_gpu() {
    CHECK(sys::open_video_window({3, 2}) == window());
    CHECK(!g_sdl.opengl);
    CHECK(g_sdl.hint == std::string(SDL_HINT_FRAMEBUFFER_ACCELERATION) + "=0");
    g_sdl.no_window = true;
    CHECK(thrown([] { (void)sys::open_video_window({3, 2}); }) ==
          "The window failed to open: refused");
}

void each_show_puts_its_picture() {
    const auto device = sys::make_video_device(window());
    device->show({}, {16, 9}, {}, nullptr);
    CHECK(g_sdl.updates == 1 && g_sdl.copied_w == 3 && g_sdl.copied_h == 2);
    CHECK(g_sdl.from == SDL_PIXELFORMAT_XBGR8888 && g_sdl.from_pitch == 64);
    // Each side takes the smaller of the picture and the window.
    device->show({}, {5, 1}, {}, nullptr);
    CHECK(g_sdl.updates == 2 && g_sdl.copied_w == 3 && g_sdl.copied_h == 1);
    CHECK(g_sdl.from_pitch == 20);
    g_sdl.no_surface = true;
    CHECK(thrown([&] { device->show({}, {3, 2}, {}, nullptr); }) ==
          "The window failed to give its surface: refused");
}

void the_wait_is_that_of_the_surface() {
    CHECK(!sys::video_waits(window()));
    CHECK(sys::video_set_wait(window(), true) && sys::video_waits(window()));
    CHECK(sys::video_set_wait(window(), false) && !sys::video_waits(window()));
}
} // namespace

int main() {
    test_begin();
    the_window_stays_off_the_gpu();
    each_show_puts_its_picture();
    the_wait_is_that_of_the_surface();
    return test_finish();
}
