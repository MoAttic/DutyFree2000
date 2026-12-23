// SPDX-License-Identifier: GPL-3.0-or-later
/** The Android hardware present path. The displayed frame is uploaded as a GLES texture and drawn
 * to the window's EGL surface, so scaling, filtering and brightness run on the GPU and no pixels
 * are copied into a locked window buffer. Every call belongs to one thread, the one that owns the
 * EGL context. */
#pragma once
#include "sys_overlay.h"
#include "sys_public.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <android/native_window.h>
#include <memory>

namespace dfs::sys {
class GlesOverlay;
/** Draws frames and overlays into an Android window through EGL and GLES 2. */
class GlesPresenter {
  public:
    /** Starts with no context. The first present creates it. */
    GlesPresenter();
    /** Destroys the context and surface. */
    ~GlesPresenter();
    /** Uploads the frame to the texture, draws it into the placed area of the window, draws the
     *  native overlay quads over it with cached GL textures and swaps. False means the window or
     *  context is unusable, and the next call starts from a fresh context. */
    bool present(ANativeWindow *window, const uint32_t *pixels, Size size,
                 Presentation presentation, const OverlayFrame *overlay = nullptr);
    /** Destroys the surface and context. Safe to call at any time and more than once. */
    void release();

  private:
    /** Creates the display, context and surface for a window and builds the programs. */
    bool open(ANativeWindow *window);
    /** Chooses the EGL config and creates the context and window surface. */
    bool create_context(ANativeWindow *window);
    /** Compiles and links the frame program and sets up its buffers and texture. */
    bool build_program();
    /** Links the frame program from its two shaders and reads its uniforms. */
    bool link_program();
    /** Points the vertex attributes at the quad buffer. */
    void bind_attributes();
    /** Selects the program, quad buffer and frame texture for a draw. */
    void bind_frame();
    /** Uploads the pixels, resizing the texture when the frame size changed. */
    void upload_frame(const uint32_t *pixels, Size size);
    /** Sets the texture filter when the presentation asks for another one. */
    void apply_filter(bool linear);
    /** Draws the placed frame and the overlay over it. */
    void draw_placed(Presentation presentation, const OverlayFrame *overlay);

    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLContext context_ = EGL_NO_CONTEXT;
    ANativeWindow *window_ = nullptr;
    GLuint program_ = 0, texture_ = 0, buffer_ = 0;
    GLint brightness_ = -1;
    Size texture_size_{};
    bool linear_ = false, filter_known_ = false;
    std::unique_ptr<GlesOverlay> overlay_;
};
} // namespace dfs::sys
