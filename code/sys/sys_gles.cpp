// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_gles.h"
#include <android/log.h>

namespace dfs::sys {
namespace {
constexpr const char *kVertex =
    "attribute vec2 position;\n"
    "attribute vec2 coord;\n"
    "varying vec2 uv;\n"
    "void main() { uv = coord; gl_Position = vec4(position, 0.0, 1.0); }\n";
constexpr const char *kFragment =
    "precision mediump float;\n"
    "uniform sampler2D frame;\n"
    "uniform float brightness;\n"
    "varying vec2 uv;\n"
    "void main() { gl_FragColor = vec4(texture2D(frame, uv).rgb * brightness, 1.0); }\n";

GLuint compile(GLenum kind, const char *source) {
    const GLuint shader = glCreateShader(kind);
    if (!shader) return 0;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, "DutyFree2000", "Shader failed: %s", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

// A triangle strip over the whole viewport. The frame's first row is on top, so the top edge reads v = 0.
constexpr GLfloat kQuad[] = {
    -1.f, -1.f, 0.f, 1.f,
    1.f,  -1.f, 1.f, 1.f,
    -1.f, 1.f,  0.f, 0.f,
    1.f,  1.f,  1.f, 0.f,
};
}  // namespace

bool GlesPresenter::build_program() {
    const GLuint vertex = compile(GL_VERTEX_SHADER, kVertex);
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, kFragment);
    if (!vertex || !fragment) {
        if (vertex) glDeleteShader(vertex);
        if (fragment) glDeleteShader(fragment);
        return false;
    }
    program_ = glCreateProgram();
    glAttachShader(program_, vertex);
    glAttachShader(program_, fragment);
    glBindAttribLocation(program_, 0, "position");
    glBindAttribLocation(program_, 1, "coord");
    glLinkProgram(program_);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) return false;
    brightness_ = glGetUniformLocation(program_, "brightness");
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "frame"), 0);
    glGenBuffers(1, &buffer_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, sizeof kQuad, kQuad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          reinterpret_cast<const void *>(2 * sizeof(GLfloat)));
    glGenTextures(1, &texture_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    return glGetError() == GL_NO_ERROR;
}

bool GlesPresenter::open(ANativeWindow *window) {
    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display_ == EGL_NO_DISPLAY || !eglInitialize(display_, nullptr, nullptr)) return false;
    const EGLint config_attributes[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                                        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!eglChooseConfig(display_, config_attributes, &config, 1, &count) || count < 1) return false;
    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, context_attributes);
    if (context_ == EGL_NO_CONTEXT) return false;
    surface_ = eglCreateWindowSurface(display_, config, window, nullptr);
    if (surface_ == EGL_NO_SURFACE) return false;
    if (!eglMakeCurrent(display_, surface_, surface_, context_)) return false;
    eglSwapInterval(display_, 1);
    ANativeWindow_acquire(window);
    window_ = window;
    if (!build_program()) return false;
    texture_size_ = {};
    filter_known_ = false;
    return true;
}

void GlesPresenter::release() {
    if (display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
        if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
        eglTerminate(display_);
    }
    display_ = EGL_NO_DISPLAY;
    surface_ = EGL_NO_SURFACE;
    context_ = EGL_NO_CONTEXT;
    program_ = texture_ = buffer_ = 0;
    texture_size_ = {};
    if (window_) ANativeWindow_release(window_);
    window_ = nullptr;
}

bool GlesPresenter::present(ANativeWindow *window, const uint32_t *pixels, Size size, Presentation presentation) {
    if (!window || !pixels || size.w <= 0 || size.h <= 0) return false;
    if (window != window_) release();
    if (display_ == EGL_NO_DISPLAY && !open(window)) {
        release();
        return false;
    }
    if (texture_size_.w != size.w || texture_size_.h != size.h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size.w, size.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        texture_size_ = size;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size.w, size.h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    }
    if (!filter_known_ || linear_ != presentation.linear) {
        const GLint filter = presentation.linear ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        linear_ = presentation.linear;
        filter_known_ = true;
    }
    EGLint width = 0, height = 0;
    eglQuerySurface(display_, surface_, EGL_WIDTH, &width);
    eglQuerySurface(display_, surface_, EGL_HEIGHT, &height);
    const Rect dest = fit_output({width, height}, presentation.widescreen);
    if (dest.x || dest.y || dest.w != width || dest.h != height) {
        glViewport(0, 0, width, height);
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    // GL measures from the bottom left corner.
    glViewport(dest.x, height - dest.y - dest.h, dest.w, dest.h);
    glUniform1f(brightness_, float(presentation.brightness) / 255.f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (glGetError() != GL_NO_ERROR || !eglSwapBuffers(display_, surface_)) {
        release();
        return false;
    }
    return true;
}
}
