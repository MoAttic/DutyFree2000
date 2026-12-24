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
#include "sys/sys_motech.h"
#include "sys/sys_overlay.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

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

/** Draws text of one size over black on both devices. The overlay shader sharpens the distance
 * field on its own path, so its edges must land where the software canvas puts them. */
void text_agrees(sys::GpuDevice &gl_device, const std::vector<uint32_t> &window, float em) {
    std::vector<uint32_t> texels(size_t(MOTECH_FONT_ATLAS_W) * MOTECH_FONT_ATLAS_H);
    for (size_t i = 0; i < texels.size(); ++i)
        texels[i] = 0x00ffffffu | uint32_t(motech_font_atlas()[i]) << 24;
    MoTechFontQuad placed[4]{};
    size_t count = 0;
    CHECK(motech_font_layout("Rg8", em, 3.0f, 44.0f, placed, 4, &count) == MOTECH_OK);
    sys::OverlayRun run;
    run.key = uint64_t(em);
    run.texture_size = {int(MOTECH_FONT_ATLAS_W), int(MOTECH_FONT_ATLAS_H)};
    run.texels = texels.data();
    run.linear = true;
    run.field_spread = float(MOTECH_FONT_SDF_SPREAD);
    for (size_t i = 0; i < count; ++i) {
        const auto &q = placed[i];
        run.quads.push_back(
            {q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0, q.u0, q.v0, q.u1, q.v1, {1, 1, 1, 1}});
    }
    const sys::Size size{kWindowSide, kWindowSide};
    const sys::OverlayFrame frame{size, {run}};
    const sys::Rect all{0, 0, size.w, size.h};
    sys::SoftGpuDevice soft;
    soft.set_output(size);
    soft.show({}, all, {}, &frame);
    gl_device.show({}, all, {}, &frame);
    size_t ink = 0;
    for (uint32_t pixel : soft.canvas())
        ink += (pixel & 0x00ffffffu) == 0x00ffffffu;
    const test::Parity result = test::parity(window, soft.canvas());
    std::printf("gl parity text %2.0f px: max %d past %.4f ink %zu\n", double(em), result.max_error,
                result.fraction_past, ink);
    CHECK(ink >= 10); // two blank pictures would agree as well
    CHECK(test::within_bar(result));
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
    std::vector<uint32_t> window(size_t(kWindowSide) * kWindowSide);
    sys::GlHost host{[] { return sys::Size{kWindowSide, kWindowSide}; },
                     [&] {
                         // Rows come from the bottom up, and the window alpha does not matter.
                         std::vector<uint32_t> rows(window.size());
                         api.ReadPixels(0, 0, kWindowSide, kWindowSide, sys::kGlRgba,
                                        sys::kGlUnsignedByte, rows.data());
                         for (size_t i = 0; i < rows.size(); ++i) {
                             const size_t row = kWindowSide - 1 - i / kWindowSide;
                             window[row * kWindowSide + i % kWindowSide] = rows[i] | 0xff000000u;
                         }
                         SDL_GL_SwapWindow(gl.window);
                     }};
    {
        // The device deletes its GL objects while the context is still current.
        sys::GlDevice device(api, std::move(host));
        std::printf("gl parity profile %s max_size %d\n",
                    gl.profile == sys::GlProfile::Es30 ? "ES 3.0" : "GL 3.3 core",
                    device.max_size());
        scenes_agree(device);
        for (float em : {12.0f, 20.0f, 31.0f})
            text_agrees(device, window, em);
    }
    SDL_GL_DestroyContext(gl.context);
    SDL_DestroyWindow(gl.window);
    SDL_Quit();
    return test_finish();
}
