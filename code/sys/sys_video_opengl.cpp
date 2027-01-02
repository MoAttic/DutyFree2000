// SPDX-License-Identifier: GPL-3.0-or-later
// The window on a GPU: a desktop OpenGL or OpenGL ES context and the GL device of MoTech in it.
#include "sys_gpu.h"
#include "sys_presenter.h"
#include "sys_report.h"
#include "sys_video_host.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <optional>
#include <stdexcept>
#include <string>

namespace dfs::sys {
namespace {
/** The context versions of the two profiles the device runs on. */
constexpr int kEsMajor = 3, kEsMinor = 0, kCoreMajor = 3, kCoreMinor = 3;

SDL_GLContext g_context;
/** The profile the context was opened with. */
MoTechGlProfile g_profile = MOTECH_GL_CORE_33;

/** Creates a window that can hold a context of the profile. */
SDL_Window *create_window(Size size, MoTechGlProfile profile) {
    const bool es = profile == MOTECH_GL_ES_30;
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        es ? SDL_GL_CONTEXT_PROFILE_ES : SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, es ? kEsMajor : kCoreMajor);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, es ? kEsMinor : kCoreMinor);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    return create_video_window(size, true);
}

/** Opens a window and a context of the profile. Null, with the reason added, when one of them
 *  fails. */
SDL_Window *open_profile(Size size, MoTechGlProfile profile, std::string &error) {
    SDL_Window *window = create_window(size, profile);
    if (window) {
        g_context = SDL_GL_CreateContext(window);
    }
    if (window && g_context) {
        return window;
    }
    error += std::string(error.empty() ? "" : "; ") + SDL_GetError();
    if (window) {
        SDL_DestroyWindow(window);
    }
    g_context = nullptr;
    return nullptr;
}

/** Reads what the current context is and writes the startup line. Presenter thread only. */
void log_context(MoTechGlProfile profile, const MoTechGpuApi &device) {
    const auto get_string =
        reinterpret_cast<decltype(&glGetString)>(SDL_GL_GetProcAddress("glGetString"));
    const auto read = [get_string](GLenum name) {
        return reinterpret_cast<const char *>(get_string(name));
    };
    const GlContextReport report{profile, read(GL_VERSION), read(GL_RENDERER), read(GL_VENDOR),
                                 gpu_timer_available(device)};
    dfs_write_text(stderr, "%s", gl_context_line(report).c_str());
}

/** The GL device of the window. It holds the context current on the presenter thread. The window
 *  itself belongs to the guest thread, which reads the drawable size and hands it over with every
 *  frame. */
class GlPresentDevice final : public PresentDevice {
  public:
    /** Takes the context over and creates the device in it. */
    GlPresentDevice(SDL_Window *window, MoTechGlProfile profile) : window_(window) {
        if (!SDL_GL_MakeCurrent(window, g_context)) {
            throw std::runtime_error(std::string("Cannot take the GL context: ") + SDL_GetError());
        }
        MoTechGlHost host{};
        host.table = MOTECH_TABLE_HEADER(MoTechGlHost);
        host.self = this;
        host.profile = profile;
        host.load = [](void *, const char *name) { return SDL_GL_GetProcAddress(name); };
        host.output_size = [](void *self, int32_t *width, int32_t *height) {
            const Size size = static_cast<const GlPresentDevice *>(self)->output_;
            *width = size.w;
            *height = size.h;
        };
        host.swap = [](void *self) { static_cast<GlPresentDevice *>(self)->swap(); };
        gl_ = create_gl_device(host);
        finish_ = reinterpret_cast<decltype(&glFinish)>(SDL_GL_GetProcAddress("glFinish"));
        if (!finish_) {
            throw std::runtime_error("The GL context has no glFinish");
        }
        log_context(profile, *motech_gpu_gl_api(gl_.get()));
    }
    GlPresentDevice(const GlPresentDevice &) = delete;
    GlPresentDevice &operator=(const GlPresentDevice &) = delete;
    /** Destroys the device while its context is current, then lets the context go. */
    ~GlPresentDevice() override {
        gl_.reset();
        (void)SDL_GL_MakeCurrent(window_, nullptr);
    }
    /** The table of the GL device. */
    const MoTechGpuApi &api() override {
        return *motech_gpu_gl_api(gl_.get());
    }
    /** Shows and swaps in an output of the size the frame came with. */
    uint64_t show(const GpuDisplay &display, Size output, Presentation placement,
                  const OverlayFrame *overlay) override {
        // The host tells MoTech the window on the glass, and MoTech turns it upright itself.
        output_ = turned_size(output, placement.turns);
        drawn_ns_ = monotonic_ns();
        backdrop_.show(api(), display, output, placement, overlay);
        return drawn_ns_;
    }
    /** Waits for the GPU, which keeps the driver from queuing swaps ahead of the screen. */
    void finish() override {
        finish_();
    }

  private:
    /** Waits for the drawing, notes the time and swaps. */
    void swap() {
        finish_();
        drawn_ns_ = monotonic_ns();
        SDL_GL_SwapWindow(window_);
    }

    SDL_Window *window_;
    Size output_{0, 0};
    uint64_t drawn_ns_ = 0; /**< When the last swap began. */
    GlDevice gl_;
    decltype(&glFinish) finish_ = nullptr;
};

} // namespace

/** See the header: the profile asked for, then the words of the driver. */
std::string gl_context_line(const GlContextReport &report) {
    const auto quoted = [](const char *text) {
        return text ? '"' + std::string(text) + '"' : std::string("unknown");
    };
    const char *asked = report.profile == MOTECH_GL_ES_30 ? "OpenGL ES 3.0" : "OpenGL 3.3 core";
    return std::string("video: asked=\"") + asked + "\" version=" + quoted(report.version) +
           " renderer=" + quoted(report.renderer) + " vendor=" + quoted(report.vendor) +
           " gpu_timer=" + (report.gpu_timer ? "available" : "unavailable") + "\n";
}

/** A device without a timer says so before its first show. */
bool gpu_timer_available(const MoTechGpuApi &device) {
    uint64_t ns = 0;
    return device.gpu_time(device.self, &ns) != MOTECH_ERR_UNSUPPORTED;
}

/** Tries desktop OpenGL, then OpenGL ES. */
std::optional<MoTechGlProfile>
open_desktop_profile(const std::function<bool(MoTechGlProfile)> &open) {
    for (const MoTechGlProfile profile : {MOTECH_GL_CORE_33, MOTECH_GL_ES_30}) {
        if (open(profile)) {
            return profile;
        }
    }
    return std::nullopt;
}

/** Opens the first profile that works. */
SDL_Window *open_video_window(Size size) {
    std::string error;
    SDL_Window *window = nullptr;
    const auto opened = open_desktop_profile([&](MoTechGlProfile tried) {
        window = open_profile(size, tried, error);
        return window != nullptr;
    });
    if (!opened) {
        throw std::runtime_error("No OpenGL 3.3 or OpenGL ES 3.0 context: " + error);
    }
    g_profile = *opened;
    // A context is current on one thread at a time, so this one lets it go for the presenter.
    if (!SDL_GL_MakeCurrent(window, nullptr)) {
        throw std::runtime_error(std::string("Cannot release the GL context: ") + SDL_GetError());
    }
    return window;
}

/** Takes the context over on the calling thread. */
std::unique_ptr<PresentDevice> make_video_device(SDL_Window *window) {
    return std::make_unique<GlPresentDevice>(window, g_profile);
}

/** Reads the swap interval of the current context. */
bool video_waits(SDL_Window *) {
    int interval = 0;
    SDL_GL_GetSwapInterval(&interval);
    return interval != 0;
}

/** Sets the swap interval of the current context. */
bool video_set_wait(SDL_Window *, bool enabled) {
    return SDL_GL_SetSwapInterval(enabled ? 1 : 0);
}
} // namespace dfs::sys
