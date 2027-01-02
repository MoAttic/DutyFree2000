// SPDX-License-Identifier: GPL-3.0-or-later
/** The EGL end of the Android GPU: one ES 3.0 context for the whole process, a window surface that
 *  comes and goes, and a stand in pbuffer while the window is away. */
#pragma once
#include "sys_public.h"
#include <memory>

extern "C" {
#include <motech/gpu.h>
}

namespace dfs::sys {
/** The EGL context of the process, made current on the thread that builds it. The context lives
 *  until the process ends, so targets and textures survive a pause. */
class EglHost {
  public:
    /** Creates the display, the ES 3.0 context and the stand in surface, and opens the GL library.
     *  Fails fast naming the step that failed. */
    EglHost();
    /** Destroys the surfaces and the context. */
    ~EglHost();
    EglHost(const EglHost &) = delete;
    EglHost &operator=(const EglHost &) = delete;
    /** Draws into the window from now on, or into the stand in when the window is null. The host
     *  keeps its own reference to the window while it draws into it. */
    void attach(ANativeWindow *window);
    /** The window the host draws into now, null for the stand in. */
    ANativeWindow *window() const;
    /** The size of the current surface in pixels. */
    Size output() const;
    /** Swaps the window surface, and does nothing for the stand in. The device calls it from C, so
     *  a lost surface is kept for require_shown and never thrown. */
    void swap();
    /** When the drawing of the last swap was done. */
    uint64_t drawn_ns() const;
    /** Fails fast when the last swap lost its surface. */
    void require_shown() const;
    /** The table a GL device needs from this host, which has to outlive the device. */
    MoTechGlHost table();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace dfs::sys
