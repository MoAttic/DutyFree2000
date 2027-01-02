// SPDX-License-Identifier: GPL-3.0-or-later
// The SDL window and its presenter against a faked SDL and GL device: the profile fallback, the
// context handed to the presenter thread, the output size of a present, VSync and display modes.
// No SDL library, window, driver or GPU.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "sys/sys_gpu.h"
#include "sys/sys_presenter.h"
#include "sys/sys_public.h"
#include "sys/sys_video_host.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <cstring>
extern "C" {
#include <motech/orientation.h>
#include <shimmy/runtime.h>
}
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
/** The faked window system and what was asked of it. */
struct FakeSdl {
    bool refuse_core = true;
    int core = 0, windows = 0, destroyed = 0;
    int width = 0, height = 0;
    int swap_interval = 1;
    bool relative = false;
    bool typing = false;
    std::thread::id context_thread, interval_thread;
    SDL_CleanupPropertyCallback cleanup = nullptr;
    void *cleanup_value = nullptr;
    std::vector<std::string> fullscreen_calls;
};
FakeSdl g_sdl;
int g_window_tag = 0, g_context_tag = 0, g_gl_tag = 0;
dfs::test::FakeGpu g_gpu;
/** The host the GL device was made with, as MoTech keeps it. */
MoTechGlHost g_host;

const GLubyte *fake_get_string(GLenum) {
    return reinterpret_cast<const GLubyte *>("fake");
}
void fake_finish() {}
SDL_Window *window() {
    return reinterpret_cast<SDL_Window *>(&g_window_tag);
}
} // namespace

extern "C" {
int motech_gpu_gl_create(const MoTechGlHost *host, MoTechGpuGl **out, char *, size_t) {
    g_host = *host;
    *out = reinterpret_cast<MoTechGpuGl *>(&g_gl_tag);
    return MOTECH_OK;
}
void motech_gpu_gl_destroy(MoTechGpuGl *) {}
const MoTechGpuApi *motech_gpu_gl_api(const MoTechGpuGl *) {
    return &g_gpu.api();
}
}

// The clock and the processor check of sys_core.cpp, which would pull in the SDL clock.
namespace dfs::sys {
uint64_t monotonic_ns() {
    static uint64_t now = 0;
    return now += 1000;
}
bool processor_ready() {
    return true;
}
} // namespace dfs::sys

bool SDL_Init(SDL_InitFlags) {
    return true;
}
const char *SDL_GetError() {
    return "refused";
}
void SDL_GL_ResetAttributes() {}
bool SDL_GL_SetAttribute(SDL_GLAttr attribute, int value) {
    if (attribute == SDL_GL_CONTEXT_PROFILE_MASK)
        g_sdl.core = value == SDL_GL_CONTEXT_PROFILE_CORE;
    return true;
}
SDL_PropertiesID SDL_CreateProperties() {
    return 1;
}
void SDL_DestroyProperties(SDL_PropertiesID) {}
bool SDL_SetStringProperty(SDL_PropertiesID, const char *, const char *) {
    return true;
}
bool SDL_SetBooleanProperty(SDL_PropertiesID, const char *, bool) {
    return true;
}
bool SDL_SetNumberProperty(SDL_PropertiesID, const char *name, Sint64 value) {
    if (std::strcmp(name, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER) == 0)
        g_sdl.width = int(value);
    if (std::strcmp(name, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER) == 0)
        g_sdl.height = int(value);
    return true;
}
SDL_Window *SDL_CreateWindowWithProperties(SDL_PropertiesID) {
    ++g_sdl.windows;
    return window();
}
void SDL_DestroyWindow(SDL_Window *) {
    ++g_sdl.destroyed;
}
SDL_GLContext SDL_GL_CreateContext(SDL_Window *) {
    if (g_sdl.core && g_sdl.refuse_core)
        return nullptr;
    return reinterpret_cast<SDL_GLContext>(&g_context_tag);
}
bool SDL_GL_MakeCurrent(SDL_Window *, SDL_GLContext context) {
    if (context)
        g_sdl.context_thread = std::this_thread::get_id();
    return true;
}
SDL_FunctionPointer SDL_GL_GetProcAddress(const char *name) {
    if (std::strcmp(name, "glGetString") == 0)
        return reinterpret_cast<SDL_FunctionPointer>(fake_get_string);
    return reinterpret_cast<SDL_FunctionPointer>(fake_finish);
}
bool SDL_GL_SwapWindow(SDL_Window *) {
    return true;
}
bool SDL_GL_GetSwapInterval(int *interval) {
    *interval = g_sdl.swap_interval;
    return true;
}
bool SDL_GL_SetSwapInterval(int interval) {
    g_sdl.interval_thread = std::this_thread::get_id();
    g_sdl.swap_interval = interval;
    return true;
}
SDL_PropertiesID SDL_GetWindowProperties(SDL_Window *) {
    return 2;
}
bool SDL_SetPointerPropertyWithCleanup(SDL_PropertiesID, const char *, void *value,
                                       SDL_CleanupPropertyCallback cleanup, void *) {
    g_sdl.cleanup = cleanup;
    g_sdl.cleanup_value = value;
    return true;
}
bool SDL_HideCursor() {
    return true;
}
bool SDL_ShowCursor() {
    return true;
}
bool SDL_GetWindowSize(SDL_Window *, int *w, int *h) {
    *w = g_sdl.width;
    *h = g_sdl.height;
    return true;
}
bool SDL_GetWindowSizeInPixels(SDL_Window *, int *w, int *h) {
    *w = g_sdl.width * 2;
    *h = g_sdl.height * 2;
    return true;
}
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *) {
    return 0;
}
const SDL_DisplayMode *SDL_GetWindowFullscreenMode(SDL_Window *) {
    return nullptr;
}
bool SDL_TextInputActive(SDL_Window *) {
    return g_sdl.typing;
}
bool SDL_StartTextInput(SDL_Window *) {
    g_sdl.typing = true;
    return true;
}
bool SDL_StopTextInput(SDL_Window *) {
    g_sdl.typing = false;
    return true;
}
bool SDL_GetWindowRelativeMouseMode(SDL_Window *) {
    return g_sdl.relative;
}
bool SDL_SetWindowRelativeMouseMode(SDL_Window *, bool enabled) {
    g_sdl.relative = enabled;
    return true;
}
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *) {
    return 1;
}
const SDL_DisplayMode *SDL_GetCurrentDisplayMode(SDL_DisplayID) {
    static const SDL_DisplayMode mode = [] {
        SDL_DisplayMode out{};
        out.refresh_rate = 59.94F;
        return out;
    }();
    return &mode;
}
SDL_DisplayMode **SDL_GetFullscreenDisplayModes(SDL_DisplayID, int *count) {
    static SDL_DisplayMode modes[2] = {};
    modes[0].w = 3440;
    modes[0].h = 1440;
    modes[0].refresh_rate = 143.998F;
    modes[1].w = 1920;
    modes[1].h = 1080;
    auto **listed = static_cast<SDL_DisplayMode **>(std::malloc(2 * sizeof(SDL_DisplayMode *)));
    if (!listed) {
        return nullptr;
    }
    listed[0] = &modes[0];
    listed[1] = &modes[1];
    *count = 2;
    return listed;
}
bool SDL_GetClosestFullscreenDisplayMode(SDL_DisplayID, int w, int h, float, bool,
                                         SDL_DisplayMode *closest) {
    *closest = {};
    closest->w = w + 1;
    closest->h = h;
    return true;
}
bool SDL_GetWindowPosition(SDL_Window *, int *x, int *y) {
    *x = 11;
    *y = 12;
    return true;
}
bool SDL_SetWindowPosition(SDL_Window *, int, int) {
    return true;
}
bool SDL_SetWindowSize(SDL_Window *, int w, int h) {
    g_sdl.width = w;
    g_sdl.height = h;
    return true;
}
bool SDL_ShowSimpleMessageBox(SDL_MessageBoxFlags, const char *, const char *, SDL_Window *) {
    return true;
}
char *SDL_GetPrefPath(const char *, const char *) {
    return nullptr;
}
void SDL_free(void *memory) {
    std::free(memory);
}
void SDL_CleanupTLS() {}
bool shimmy_video_fullscreen(SDL_Window *, bool on, const MoTechDisplayMode *mode) {
    g_sdl.fullscreen_calls.push_back(!on ? "windowed" : mode ? "exclusive" : "desktop");
    return true;
}
bool shimmy_video_resize(SDL_Window *, int w, int h) {
    g_sdl.width = w;
    g_sdl.height = h;
    return true;
}

namespace {
using namespace dfs;

void the_display_is_closed_before_the_window() {
    CHECK(!sys::window_open() && sys::display_refresh_mhz() == 0);
    CHECK(sys::display_modes().empty());
    bool refused = false;
    try {
        (void)sys::presenter();
    } catch (const std::logic_error &) {
        refused = true;
    }
    CHECK(refused);
}

void the_window_falls_back_to_es_and_hands_the_context_over() {
    sys::open_window({419, 1999});
    CHECK(sys::window_open() && g_sdl.windows == 2 && g_sdl.destroyed == 1);
    sys::presenter().present({}, {}, nullptr);
    const sys::NativeInput input = sys::presenter().present({}, {}, nullptr);
    CHECK(input.output.w == 838 && input.output.h == 3998);
    CHECK(sys::presenter().output().w == 838);
    CHECK(sys::display_refresh_mhz() == 59940);
    const auto modes = sys::display_modes();
    CHECK(modes.size() == 2 && modes[0].width == 3440 && modes[0].height == 1440);
    CHECK(modes[0].refresh_mhz == 143998 && modes[1].refresh_mhz == 0);
    // VSync is set on the thread that holds the context.
    CHECK(sys::display().vsync);
    CHECK(sys::set_vsync(false));
    CHECK(!sys::display().vsync);
    CHECK(g_sdl.interval_thread == g_sdl.context_thread &&
          g_sdl.context_thread != std::this_thread::get_id());
    sys::relative_mouse(true);
    CHECK(g_sdl.relative);
    sys::text_input(true);
    CHECK(g_sdl.typing);
    sys::text_input(false);
    CHECK(!g_sdl.typing);
}

void display_modes_are_applied_and_restored() {
    sys::save_display();
    CHECK(sys::set_mode({800, 600}, 1, false).empty());
    CHECK(g_sdl.width == 800 && g_sdl.fullscreen_calls.back() == "desktop");
    CHECK(sys::set_mode({800, 600}, 2, false).empty());
    CHECK(g_sdl.fullscreen_calls.back() == "exclusive");
    CHECK(sys::set_mode({800, 600}, 2, true) == "Fullscreen resolution is unavailable");
    sys::restore_display();
    CHECK(g_sdl.width == 419 && g_sdl.height == 1999);
    CHECK(g_sdl.fullscreen_calls.back() == "windowed");
}

/** At every turn the GL device names the window on the glass as its output, which MoTech turns
 *  upright, and a menu show covers the whole of that upright picture. */
void the_gl_output_is_the_window_at_every_turn() {
    g_sdl.width = 960;
    g_sdl.height = 540;
    for (uint32_t turns = 0; turns < MOTECH_ORIENTATION_TURNS; ++turns) {
        sys::set_screen_turns(turns);
        const sys::Size upright = sys::presenter().output();
        const auto device = sys::make_video_device(window());
        sys::Presentation placement;
        placement.turns = turns;
        placement.backdrop = sys::Backdrop::Alone;
        g_gpu.clear();
        device->show({}, upright, placement, nullptr);
        int32_t width = 0, height = 0;
        g_host.output_size(g_host.self, &width, &height);
        CHECK(width == 1920 && height == 1080);
        int32_t across = 0, down = 0;
        CHECK(motech_orientation_size(turns, width, height, &across, &down) == MOTECH_OK);
        CHECK(across == upright.w && down == upright.h);
        CHECK(g_gpu.shows().size() == 1);
        const MoTechGpuRect dest = g_gpu.shows().back().show.dest;
        CHECK(dest.x == 0 && dest.y == 0 && dest.width == across && dest.height == down);
    }
    sys::set_screen_turns(0);
}

/** A quarter turn in Windowed mode keeps the landscape window, so the upright picture is portrait
 *  and the smoke of a menu fills it to both edges of the window. */
void a_quarter_turn_keeps_the_landscape_window() {
    for (const uint32_t turns : {1U, 3U}) {
        sys::set_screen_turns(turns);
        CHECK(sys::set_mode({960, 540}, 0, false).empty());
        CHECK(g_sdl.width == 960 && g_sdl.height == 540);
        const sys::Size upright = sys::presenter().output();
        CHECK(upright.w == 1080 && upright.h == 1920);
        const auto device = sys::make_video_device(window());
        sys::Presentation placement;
        placement.turns = turns;
        placement.backdrop = sys::Backdrop::Around;
        g_gpu.clear();
        device->show({}, upright, placement, nullptr);
        CHECK(g_gpu.shows().size() == 1);
        const MoTechGpuRect dest = g_gpu.shows().back().show.dest;
        CHECK(dest.x == 0 && dest.y == 0 && dest.width == upright.w && dest.height == upright.h);
    }
    sys::set_screen_turns(0);
}
} // namespace

int main() {
    test_begin();
    the_display_is_closed_before_the_window();
    the_window_falls_back_to_es_and_hands_the_context_over();
    display_modes_are_applied_and_restored();
    the_gl_output_is_the_window_at_every_turn();
    a_quarter_turn_keeps_the_landscape_window();
    // SDL drops the window properties before it unloads GL, which ends the presenter thread.
    g_sdl.cleanup(nullptr, g_sdl.cleanup_value);
    return test_finish();
}
