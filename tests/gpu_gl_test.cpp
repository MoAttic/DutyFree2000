// SPDX-License-Identifier: GPL-3.0-or-later
// The GL device on the driver of this machine, in a hidden window made as the game makes its own.
// MoTech checks the pictures against its software device, at the sizes and rates below. A host that
// cannot open a GL context reports the test as skipped, never as a pass.
#include "dfs_check.h"
#include "sys/sys_gpu.h"
#include "sys/sys_report.h"
#include <SDL3/SDL.h>
#include <cstdio>

extern "C" {
#include <motech/conformance.h>
}

using namespace dfs;

namespace {
/** The status ctest reads as a skipped test. */
constexpr int kSkipStatus = 77;
/** The size the hidden window opens with. */
constexpr int kWindowSide = 64;
/** The outputs and the targets shown on them: one past any GPU and two odd shapes. */
constexpr MoTechConformanceGpuSize kSizes[] = {
    {20000, 10984, 640, 448}, {1337, 777, 1337, 777}, {419, 1999, 419, 1999}};
/** The shows of one second, above and below the lists of that second. */
constexpr uint32_t kShowRates[] = {984, 37};
constexpr uint32_t kListRate = 60;

/** A hidden window, the context made on it and the output the device is told. */
struct Window {
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    MoTechGlProfile profile = MOTECH_GL_ES_30;
    int32_t width = kWindowSide, height = kWindowSide;
    int32_t limit = 0; /**< A larger output is only claimed, since the device refuses it first. */
};

/** Opens a hidden window that can hold the context. */
SDL_Window *hidden_window(int32_t width, int32_t height) {
    return SDL_CreateWindow("gpu", width, height, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
}

/** Opens a hidden window with a context of a profile. */
bool open_window(Window &w, MoTechGlProfile profile) {
    const bool es = profile == MOTECH_GL_ES_30;
    w.profile = profile;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, es ? 0 : 3);
    w.window = hidden_window(kWindowSide, kWindowSide);
    w.context = w.window ? SDL_GL_CreateContext(w.window) : nullptr;
    if (!w.context && w.window) {
        SDL_DestroyWindow(w.window);
        w.window = nullptr;
    }
    return w.context != nullptr;
}

/** Moves the context to a window of the size of the next shows. A window of a host without a screen
 *  keeps the size it was opened with. */
int set_output(void *user, int32_t width, int32_t height) {
    Window &w = *static_cast<Window *>(user);
    w.width = width;
    w.height = height;
    if (width > w.limit || height > w.limit) {
        return MOTECH_OK;
    }
    SDL_Window *fresh = hidden_window(width, height);
    if (!fresh || !SDL_GL_MakeCurrent(fresh, w.context)) {
        return MOTECH_ERR_IO;
    }
    SDL_DestroyWindow(w.window);
    w.window = fresh;
    int got_width = 0, got_height = 0;
    SDL_GetWindowSizeInPixels(w.window, &got_width, &got_height);
    return got_width == width && got_height == height ? MOTECH_OK : MOTECH_ERR_IO;
}

/** What the device needs from the window. */
MoTechGlHost host_of(Window &w) {
    MoTechGlHost host{};
    host.table = MOTECH_TABLE_HEADER(MoTechGlHost);
    host.self = &w;
    host.profile = w.profile;
    host.load = [](void *, const char *name) { return SDL_GL_GetProcAddress(name); };
    host.output_size = [](void *self, int32_t *width, int32_t *height) {
        *width = static_cast<Window *>(self)->width;
        *height = static_cast<Window *>(self)->height;
    };
    host.swap = [](void *self) { SDL_GL_SwapWindow(static_cast<Window *>(self)->window); };
    return host;
}

/** Runs every check of MoTech on the device of one profile. */
void check_profile(Window &w) {
    const sys::GlDevice gl = sys::create_gl_device(host_of(w));
    const MoTechGpuApi &api = *motech_gpu_gl_api(gl.get());
    MoTechGpuLimits limits{};
    limits.table = MOTECH_TABLE_HEADER(MoTechGpuLimits);
    CHECK(api.limits(api.self, &limits) == MOTECH_OK);
    w.limit = limits.output_side;
    const MoTechConformanceGpu stage = {&api, set_output, &w};
    MoTechConformance report;
    motech_conformance_init(
        &report, [](void *, const char *line) { dfs_write_text(stderr, "%s\n", line); }, nullptr);
    CHECK(motech_conformance_gpu(&report, &stage) == MOTECH_OK);
    for (const MoTechConformanceGpuSize &size : kSizes) {
        CHECK(motech_conformance_gpu_size(&report, &stage, &size) == MOTECH_OK);
    }
    for (const uint32_t shows : kShowRates) {
        CHECK(motech_conformance_gpu_rate(&report, &stage, shows, kListRate) == MOTECH_OK);
    }
    std::printf("gl %s: %u checks passed, %u failed, output side %d\n",
                w.profile == MOTECH_GL_ES_30 ? "ES 3.0" : "3.3 core", report.passed, report.failed,
                limits.output_side);
}
} // namespace

/** Checks each profile the driver has. The CPU budget does not apply, since a driver spends its own
 *  time. */
int main() {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("gl skipped: no video (%s)\n", SDL_GetError());
        return kSkipStatus;
    }
    int opened = 0;
    for (const MoTechGlProfile profile : {MOTECH_GL_ES_30, MOTECH_GL_CORE_33}) {
        Window w;
        if (!open_window(w, profile)) {
            std::printf("gl profile %u has no context (%s)\n", unsigned(profile), SDL_GetError());
            continue;
        }
        ++opened;
        check_profile(w);
        SDL_GL_DestroyContext(w.context);
        SDL_DestroyWindow(w.window);
    }
    SDL_Quit();
    return opened == 0 ? kSkipStatus : test_finish();
}
