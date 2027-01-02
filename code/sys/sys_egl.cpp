// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_egl.h"
#include <EGL/egl.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <stdexcept>
#include <string>

namespace dfs::sys {
namespace {
/** The bits of each color channel the surfaces ask for. */
constexpr EGLint kChannelBits = 8;
/** The OpenGL ES major version of the context. */
constexpr EGLint kContextVersion = 3;
/** The renderable type bit of an ES 3 config, which the EGL header names only in its extensions. */
constexpr EGLint kEs3Bit = 0x40;
/** The side of the stand in surface in pixels. */
constexpr EGLint kStandInSide = 1;
/** The library the GL functions come from. */
constexpr const char *kGlLibrary = "libGLESv3.so";
/** The swap interval of the window surface, one wait per display refresh. */
constexpr EGLint kSwapInterval = 1;

/** The library handle of the GL loader. */
void *g_library = nullptr;

/** Finds a GL function by name in the linked library, else through EGL for extensions. */
MoTechGlFn find_function(void *, const char *name) {
    if (void *found = dlsym(g_library, name)) {
        return reinterpret_cast<MoTechGlFn>(found);
    }
    return eglGetProcAddress(name);
}

/** Fails fast with a step name when an EGL call returned false. */
void require(bool ok, const char *step) {
    if (!ok) {
        throw std::runtime_error(std::string("EGL failed to ") + step);
    }
}
} // namespace

/** Everything EGL the host holds. */
struct EglHost::Impl {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface stand_in = EGL_NO_SURFACE;
    EGLSurface surface = EGL_NO_SURFACE;
    ANativeWindow *window = nullptr;
    bool swapped = true;
    uint64_t drawn_ns = 0;
};

/** Brings up EGL, makes the stand in current and opens the GL library. */
EglHost::EglHost() : impl_(std::make_unique<Impl>()) {
    Impl &e = *impl_;
    e.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    require(e.display != EGL_NO_DISPLAY && eglInitialize(e.display, nullptr, nullptr),
            "initialize the display");
    const EGLint config_attributes[] = {
        EGL_RENDERABLE_TYPE, kEs3Bit,      EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
        EGL_RED_SIZE,        kChannelBits, EGL_GREEN_SIZE,   kChannelBits,
        EGL_BLUE_SIZE,       kChannelBits, EGL_NONE};
    EGLint count = 0;
    require(eglChooseConfig(e.display, config_attributes, &e.config, 1, &count) && count >= 1,
            "choose an ES 3 config");
    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, kContextVersion, EGL_NONE};
    e.context = eglCreateContext(e.display, e.config, EGL_NO_CONTEXT, context_attributes);
    require(e.context != EGL_NO_CONTEXT, "create the context");
    const EGLint pbuffer_attributes[] = {EGL_WIDTH, kStandInSide, EGL_HEIGHT, kStandInSide,
                                         EGL_NONE};
    e.stand_in = eglCreatePbufferSurface(e.display, e.config, pbuffer_attributes);
    require(e.stand_in != EGL_NO_SURFACE, "create the stand in surface");
    require(eglMakeCurrent(e.display, e.stand_in, e.stand_in, e.context),
            "make the context current");
    g_library = dlopen(kGlLibrary, RTLD_NOW);
    require(g_library != nullptr, "open the GL library");
}

/** Destroys the surfaces and the context. */
EglHost::~EglHost() {
    Impl &e = *impl_;
    eglMakeCurrent(e.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    attach(nullptr);
    eglDestroySurface(e.display, e.stand_in);
    eglDestroyContext(e.display, e.context);
    eglTerminate(e.display);
}

/** Moves the drawing to a window surface, or back to the stand in. */
void EglHost::attach(ANativeWindow *window) {
    Impl &e = *impl_;
    if (window == e.window) {
        return;
    }
    require(eglMakeCurrent(e.display, e.stand_in, e.stand_in, e.context), "leave the window");
    if (e.surface != EGL_NO_SURFACE) {
        eglDestroySurface(e.display, e.surface);
        e.surface = EGL_NO_SURFACE;
    }
    if (e.window) {
        ANativeWindow_release(e.window);
        e.window = nullptr;
    }
    if (!window) {
        return;
    }
    e.surface = eglCreateWindowSurface(e.display, e.config, window, nullptr);
    require(e.surface != EGL_NO_SURFACE, "create the window surface");
    ANativeWindow_acquire(window);
    e.window = window;
    require(eglMakeCurrent(e.display, e.surface, e.surface, e.context), "enter the window");
    eglSwapInterval(e.display, kSwapInterval);
}

/** Reads the window the host draws into. */
ANativeWindow *EglHost::window() const {
    return impl_->window;
}

/** Reads the size of the current surface. */
Size EglHost::output() const {
    const Impl &e = *impl_;
    EGLint width = 0, height = 0;
    const EGLSurface current = e.surface != EGL_NO_SURFACE ? e.surface : e.stand_in;
    eglQuerySurface(e.display, current, EGL_WIDTH, &width);
    eglQuerySurface(e.display, current, EGL_HEIGHT, &height);
    return {width, height};
}

/** Swaps the window surface and remembers when the surface was lost. */
void EglHost::swap() {
    Impl &e = *impl_;
    const auto finish = reinterpret_cast<void (*)()>(find_function(nullptr, "glFinish"));
    finish();
    e.drawn_ns = monotonic_ns();
    e.swapped = e.surface == EGL_NO_SURFACE || eglSwapBuffers(e.display, e.surface);
    // Waits for the GPU, which keeps the driver from queuing swaps ahead of the screen.
    finish();
}

/** Reads the time of the last swap. */
uint64_t EglHost::drawn_ns() const {
    return impl_->drawn_ns;
}

/** Fails fast when the last swap lost its surface. */
void EglHost::require_shown() const {
    require(impl_->swapped, "swap the window surface");
}

/** Builds the table of this host. */
MoTechGlHost EglHost::table() {
    MoTechGlHost host{};
    host.table = MOTECH_TABLE_HEADER(MoTechGlHost);
    host.self = this;
    host.profile = MOTECH_GL_ES_30;
    host.load = find_function;
    host.output_size = [](void *self, int32_t *width, int32_t *height) {
        const Size size = static_cast<const EglHost *>(self)->output();
        *width = size.w;
        *height = size.h;
    };
    host.swap = [](void *self) { static_cast<EglHost *>(self)->swap(); };
    return host;
}
} // namespace dfs::sys
