// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_gles.h"
#include <android/log.h>
#include <initializer_list>
#include <span>
#include <unordered_map>
#include <vector>

namespace dfs::sys {
namespace {
/** The bits of each color channel the window surface asks for. */
constexpr EGLint kChannelBits = 8;
/** The OpenGL ES major version of the context. */
constexpr EGLint kContextVersion = 2;
/** Floats per vertex of the frame quad: two for position and two for texture coordinate. */
constexpr GLsizei kFrameVertexFloats = 4;
/** The size of the shader log buffer in bytes. */
constexpr GLsizei kShaderLogBytes = 512;
/** The row alignment of uploaded pixels in bytes. */
constexpr GLint kUnpackAlignment = 4;
/** The vertex attribute slots of the frame and overlay programs. */
constexpr GLuint kPositionSlot = 0, kCoordSlot = 1, kTintSlot = 2;
/** The float counts of one vertex attribute. */
constexpr GLint kPairFloats = 2, kColorFloats = 4;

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

/** Compiles one shader and returns its name, or zero after logging why it failed. */
GLuint compile(GLenum kind, const char *source) {
    const GLuint shader = glCreateShader(kind);
    if (!shader) {
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[kShaderLogBytes];
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, "DutyFree2000", "Shader failed: %s", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

/** Compiles two shaders, binds the attributes in order and links them. Zero when any step fails. */
GLuint link_shaders(const char *vertex_source, const char *fragment_source,
                    std::initializer_list<const char *> attributes) {
    const GLuint vertex = compile(GL_VERTEX_SHADER, vertex_source);
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragment_source);
    if (!vertex || !fragment) {
        if (vertex) {
            glDeleteShader(vertex);
        }
        if (fragment) {
            glDeleteShader(fragment);
        }
        return 0;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    GLuint slot = 0;
    for (const char *name : attributes) {
        glBindAttribLocation(program, slot++, name);
    }
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    return ok ? program : 0;
}

// A triangle strip over the whole viewport. The frame's first row is on top, so the top edge reads
// v = 0.
constexpr GLfloat kQuad[] = {
    -1.f, -1.f, 0.f, 1.f, 1.f, -1.f, 1.f, 1.f, -1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f, 0.f,
};
constexpr const char *kOverlayVertex =
    "attribute vec2 position;\n"
    "attribute vec2 coord;\n"
    "attribute vec4 tint;\n"
    "varying vec2 uv;\n"
    "varying vec4 color;\n"
    "void main() { uv = coord; color = tint; gl_Position = vec4(position, 0.0, 1.0); }\n";
constexpr const char *kOverlayFragment =
    "precision mediump float;\n"
    "uniform sampler2D atlas;\n"
    "varying vec2 uv;\n"
    "varying vec4 color;\n"
    "void main() { gl_FragColor = texture2D(atlas, uv) * color; }\n";

/** Points an attribute slot at floats of the bound buffer, counted from the vertex start. */
void attribute(GLuint slot, GLint floats, GLsizei stride, size_t offset_floats) {
    glEnableVertexAttribArray(slot);
    glVertexAttribPointer(slot, floats, GL_FLOAT, GL_FALSE, stride,
                          reinterpret_cast<const void *>(offset_floats * sizeof(GLfloat)));
}
} // namespace

/** The GLES end of the native overlay: one alpha blended program, a streamed vertex buffer, a white
 *  texel for quads without a texture and one GL texture per key, uploaded once and kept until the
 *  context goes away. */
class GlesOverlay final : public OverlayDevice {
  public:
    /** Builds the program, the vertex buffer and the white texture, and false when any fails. */
    bool build() {
        program_ = link_shaders(kOverlayVertex, kOverlayFragment, {"position", "coord", "tint"});
        if (!program_) {
            return false;
        }
        glUseProgram(program_);
        glUniform1i(glGetUniformLocation(program_, "atlas"), 0);
        glGenBuffers(1, &buffer_);
        const uint32_t white = 0xffffffffu;
        white_ = make_texture({1, 1}, &white, false);
        return white_ != 0 && glGetError() == GL_NO_ERROR;
    }
    /** Drops every name because the context is gone or about to be. */
    void forget() {
        textures_.clear();
        program_ = buffer_ = white_ = 0;
        surface_ = {};
    }
    /** Sets the state an overlay draw needs, with the output measured in pixels. */
    void begin(Size surface) {
        surface_ = surface;
        glUseProgram(program_);
        glBindBuffer(GL_ARRAY_BUFFER, buffer_);
        const GLsizei stride = sizeof(OverlayVertex);
        attribute(kPositionSlot, kPairFloats, stride, 0);
        attribute(kCoordSlot, kPairFloats, stride, kPairFloats);
        attribute(kTintSlot, kColorFloats, stride, kColorFloats);
        glActiveTexture(GL_TEXTURE0);
        glViewport(0, 0, surface.w, surface.h);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    /** Restores the state the frame draw expects. */
    void end() {
        glDisableVertexAttribArray(kTintSlot);
        glDisable(GL_BLEND);
    }
    /** Says whether a texture is cached under the key. */
    bool has(uint64_t key) const override {
        return textures_.count(key) != 0;
    }
    /** Creates and caches a texture under the key, and false when GL gives no name. */
    bool upload(uint64_t key, Size size, const uint32_t *texels, bool linear) override {
        if (size.w <= 0 || size.h <= 0 || !texels) {
            return false;
        }
        const GLuint name = make_texture(size, texels, linear);
        if (!name) {
            return false;
        }
        textures_[key] = name;
        return true;
    }
    /** Draws the triangles with the cached texture of the key, or the white texel for key 0. */
    void draw(uint64_t key, std::span<const OverlayVertex> vertices) override {
        if (surface_.w <= 0 || surface_.h <= 0 || vertices.empty()) {
            return;
        }
        GLuint name = white_;
        if (key != 0) {
            auto it = textures_.find(key);
            if (it == textures_.end()) {
                return;
            }
            name = it->second;
        }
        device_.assign(vertices.begin(), vertices.end());
        for (auto &v : device_) {
            v.x = v.x * 2.f / float(surface_.w) - 1.f;
            v.y = 1.f - v.y * 2.f / float(surface_.h);
        }
        glBindTexture(GL_TEXTURE_2D, name);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(device_.size() * sizeof(OverlayVertex)),
                     device_.data(), GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(device_.size()));
    }

  private:
    /** Creates a clamped texture of the given filter from 0xAABBGGRR texels, zero on failure. */
    static GLuint make_texture(Size size, const uint32_t *texels, bool linear) {
        GLuint name = 0;
        glGenTextures(1, &name);
        if (!name) {
            return 0;
        }
        glBindTexture(GL_TEXTURE_2D, name);
        const GLint filter = linear ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size.w, size.h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     texels);
        return name;
    }

    GLuint program_ = 0, buffer_ = 0, white_ = 0;
    Size surface_{};
    std::unordered_map<uint64_t, GLuint> textures_;
    std::vector<OverlayVertex> device_;
};

/** Starts with no context. */
GlesPresenter::GlesPresenter() = default;

/** Releases the context and surface. */
GlesPresenter::~GlesPresenter() {
    release();
}

/** Points the two frame attributes at the quad buffer. */
void GlesPresenter::bind_attributes() {
    const GLsizei stride = kFrameVertexFloats * sizeof(GLfloat);
    attribute(kPositionSlot, kPairFloats, stride, 0);
    attribute(kCoordSlot, kPairFloats, stride, kPairFloats);
}

/** Selects the frame program, quad buffer and texture. */
void GlesPresenter::bind_frame() {
    glUseProgram(program_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    bind_attributes();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
}

/** Links the frame program and reads the brightness uniform. */
bool GlesPresenter::link_program() {
    program_ = link_shaders(kVertex, kFragment, {"position", "coord"});
    if (!program_) {
        return false;
    }
    brightness_ = glGetUniformLocation(program_, "brightness");
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "frame"), 0);
    return true;
}

/** Builds the frame program, the quad buffer and the texture, then the overlay when it can. */
bool GlesPresenter::build_program() {
    if (!link_program()) {
        return false;
    }
    glGenBuffers(1, &buffer_);
    glBindBuffer(GL_ARRAY_BUFFER, buffer_);
    glBufferData(GL_ARRAY_BUFFER, sizeof kQuad, kQuad, GL_STATIC_DRAW);
    bind_attributes();
    glGenTextures(1, &texture_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, kUnpackAlignment);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    if (glGetError() != GL_NO_ERROR) {
        return false;
    }
    // A failed overlay program leaves the frame presenting without menus rather than losing the
    // context.
    overlay_ = std::make_unique<GlesOverlay>();
    if (!overlay_->build()) {
        overlay_.reset();
    }
    glGetError();
    return true;
}

/** Chooses an RGB window config and creates the ES 2 context and window surface for it. */
bool GlesPresenter::create_context(ANativeWindow *window) {
    const EGLint config_attributes[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE,        kChannelBits,       EGL_GREEN_SIZE,   kChannelBits,
        EGL_BLUE_SIZE,       kChannelBits,       EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    if (!eglChooseConfig(display_, config_attributes, &config, 1, &count) || count < 1) {
        return false;
    }
    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, kContextVersion, EGL_NONE};
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, context_attributes);
    if (context_ == EGL_NO_CONTEXT) {
        return false;
    }
    surface_ = eglCreateWindowSurface(display_, config, window, nullptr);
    return surface_ != EGL_NO_SURFACE;
}

/** Brings up EGL for a window and builds what the draw needs. */
bool GlesPresenter::open(ANativeWindow *window) {
    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display_ == EGL_NO_DISPLAY || !eglInitialize(display_, nullptr, nullptr)) {
        return false;
    }
    if (!create_context(window) || !eglMakeCurrent(display_, surface_, surface_, context_)) {
        return false;
    }
    eglSwapInterval(display_, 1);
    ANativeWindow_acquire(window);
    window_ = window;
    if (!build_program()) {
        return false;
    }
    texture_size_ = {};
    filter_known_ = false;
    return true;
}

/** Destroys the context, surface and window reference and forgets every GL name. */
void GlesPresenter::release() {
    // Destroying the context frees its textures and buffers, so the overlay only drops its names.
    if (overlay_) {
        overlay_->forget();
    }
    overlay_.reset();
    if (display_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT) {
            eglDestroyContext(display_, context_);
        }
        if (surface_ != EGL_NO_SURFACE) {
            eglDestroySurface(display_, surface_);
        }
        eglTerminate(display_);
    }
    display_ = EGL_NO_DISPLAY;
    surface_ = EGL_NO_SURFACE;
    context_ = EGL_NO_CONTEXT;
    program_ = texture_ = buffer_ = 0;
    texture_size_ = {};
    if (window_) {
        ANativeWindow_release(window_);
    }
    window_ = nullptr;
}

/** Uploads the frame, creating the texture storage again when the size changed. */
void GlesPresenter::upload_frame(const uint32_t *pixels, Size size) {
    if (texture_size_.w != size.w || texture_size_.h != size.h) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size.w, size.h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     pixels);
        texture_size_ = size;
        return;
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size.w, size.h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

/** Switches the texture between nearest and linear sampling when the setting changed. */
void GlesPresenter::apply_filter(bool linear) {
    if (filter_known_ && linear_ == linear) {
        return;
    }
    const GLint filter = linear ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    linear_ = linear;
    filter_known_ = true;
}

/** Draws the frame into its placed area with borders cleared, then the overlay over it. */
void GlesPresenter::draw_placed(Presentation presentation, const OverlayFrame *overlay) {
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
    if (overlay && !overlay->empty() && overlay_) {
        // Menu and counter quads draw over the placed frame from cached GL textures. No pixel of
        // the frame is touched.
        overlay_->begin({width, height});
        OverlayPainter{*overlay_}.draw(*overlay, dest);
        overlay_->end();
    }
}

/** Presents one frame, opening or replacing the context as the window needs. */
bool GlesPresenter::present(ANativeWindow *window, const uint32_t *pixels, Size size,
                            Presentation presentation, const OverlayFrame *overlay) {
    if (!window || !pixels || size.w <= 0 || size.h <= 0) {
        return false;
    }
    if (window != window_) {
        release();
    }
    if (display_ == EGL_NO_DISPLAY && !open(window)) {
        release();
        return false;
    }
    bind_frame();
    upload_frame(pixels, size);
    apply_filter(presentation.linear);
    draw_placed(presentation, overlay);
    if (glGetError() != GL_NO_ERROR || !eglSwapBuffers(display_, surface_)) {
        release();
        return false;
    }
    return true;
}
} // namespace dfs::sys
