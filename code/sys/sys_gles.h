// SPDX-License-Identifier: GPL-3.0-or-later
// The Android hardware present path. The displayed frame is uploaded as a GLES texture and drawn to the window's EGL
// surface, so scaling, filtering and brightness run on the GPU and no pixels are copied into a locked window buffer.
// Every call belongs to one thread, the one that owns the EGL context.
#pragma once
#include "sys_public.h"
#include <android/native_window.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>

namespace dfs::sys {
class GlesPresenter {
public:
    ~GlesPresenter() { release(); }
    // Uploads the frame to the texture, draws it into the placed area of the window and swaps. False means the
    // window or context is unusable, and the next call starts from a fresh context.
    bool present(ANativeWindow *window, const uint32_t *pixels, Size size, Presentation presentation);
    // Destroys the surface and context. Safe to call at any time and more than once.
    void release();

private:
    bool open(ANativeWindow *window);
    bool build_program();

    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    ANativeWindow *window_ = nullptr;
    GLuint program_ = 0, texture_ = 0, buffer_ = 0;
    GLint brightness_ = -1;
    Size texture_size_{};
    bool linear_ = false, filter_known_ = false;
};
}
