// SPDX-License-Identifier: GPL-3.0-or-later
// The GL device against the soft device on the same command lists, in a hidden window. Every
// parity scene runs on both and must agree within the visual bar, and the GL pixels must also meet
// the analytic image. A host that cannot open a GL context reports the test as skipped, never as a
// pass.
#include "dfs_check.h"
#include "fakes/parity.h"
#include "sys/sys_gl_api.h"
#include "sys/sys_gpu.h"
#include "sys/sys_gpu_gl.h"
#include "sys/sys_gpu_soft.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <memory>
#include <utility>

using namespace dfs;

namespace {
/** The status ctest reads as a skipped test. */
constexpr int kSkipStatus = 77;
/** The size of the hidden window the context needs. */
constexpr int kWindowSide = 64;
/** The versions of the two profiles the host asks for. */
constexpr int kEsMajor = 3, kEsMinor = 0;
constexpr int kCoreMajor = 3, kCoreMinor = 3;

/** A hidden window and the GL context made on it. */
struct GlContext {
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    sys::GlProfile profile = sys::GlProfile::Es30;
};

/** Asks SDL for one profile and tries to open a hidden window with a context of it. */
bool open_profile(GlContext &gl, int profile_mask, int major, int minor) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, profile_mask);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
    gl.window = SDL_CreateWindow("gpu parity", kWindowSide, kWindowSide,
                                 SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!gl.window) {
        return false;
    }
    gl.context = SDL_GL_CreateContext(gl.window);
    if (!gl.context) {
        SDL_DestroyWindow(gl.window);
        gl.window = nullptr;
    }
    return gl.context != nullptr;
}

/** Opens a context with ES 3.0 first and GL 3.3 core second, as the host does. */
bool open_context(GlContext &gl) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "no video: %s\n", SDL_GetError());
        return false;
    }
    gl.profile = sys::GlProfile::Es30;
    if (open_profile(gl, SDL_GL_CONTEXT_PROFILE_ES, kEsMajor, kEsMinor)) {
        return true;
    }
    gl.profile = sys::GlProfile::Core33;
    return open_profile(gl, SDL_GL_CONTEXT_PROFILE_CORE, kCoreMajor, kCoreMinor);
}

/** Looks a GL function up through SDL for the function table. */
void *load_symbol(const char *name) {
    return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name));
}

/** Runs every scene on the soft device and the GL device and checks the three pairings. */
void scenes_agree(sys::GpuDevice &gl_device) {
    for (const test::ParityScene &scene : test::parity_scenes()) {
        sys::SoftGpuDevice soft;
        const std::vector<uint32_t> reference = test::run_scene(soft, scene);
        const std::vector<uint32_t> drawn = test::run_scene(gl_device, scene);
        const test::Parity against_soft = test::parity(drawn, reference);
        const test::Parity against_math = test::parity(drawn, scene.expected);
        std::printf("gl parity %-18s soft: max %d past %.4f  analytic: max %d past %.4f\n",
                    scene.name, against_soft.max_error, against_soft.fraction_past,
                    against_math.max_error, against_math.fraction_past);
        CHECK(test::within_bar(against_soft));
        CHECK(test::within_bar(against_math));
        sys::GpuCommandList drop;
        sys::GpuCommand gone;
        gone.kind = sys::GpuCommand::Kind::DestroyTarget;
        gone.target = test::kSceneTarget;
        sys::GpuCommand gone_texture;
        gone_texture.kind = sys::GpuCommand::Kind::DestroyTexture;
        gone_texture.texture = test::kSceneTexture;
        drop.commands = {gone, gone_texture};
        gl_device.replay(drop);
    }
}
} // namespace

/** Opens the context, runs the scenes and tears the window down. The CPU budget does not apply,
 *  since a driver spends its own time. */
int main() {
    GlContext gl;
    if (!open_context(gl)) {
        std::printf("gl parity skipped: no GL context (%s)\n", SDL_GetError());
        return kSkipStatus;
    }
    const sys::GlApi api = sys::GlApi::load(load_symbol, gl.profile);
    sys::GlHost host{[] { return sys::Size{kWindowSide, kWindowSide}; },
                     [&gl] { SDL_GL_SwapWindow(gl.window); }};
    {
        // The device deletes its GL objects while the context is still current.
        sys::GlDevice device(api, std::move(host));
        std::printf("gl parity profile %s max_size %d\n",
                    gl.profile == sys::GlProfile::Es30 ? "ES 3.0" : "GL 3.3 core",
                    device.max_size());
        scenes_agree(device);
    }
    SDL_GL_DestroyContext(gl.context);
    SDL_DestroyWindow(gl.window);
    SDL_Quit();
    return test_finish();
}
