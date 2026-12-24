// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_gpu_gl.h"
#include "sys_overlay.h"
#include "sys_soft_canvas.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dfs::sys {
namespace {
/** The vec4 slots of the uniform block of one draw. */
constexpr size_t kUniformVectors = 7;
/** The floats of one vec4. */
constexpr size_t kVectorFloats = 4;
/** The uniform buffer binding point of the draw block. */
constexpr uint32_t kUniformBinding = 0;
/** The bytes of a shader or program log the device reads. */
constexpr int32_t kLogBytes = 2048;
/** The attribute counts of one GpuVertex: position, texture, color and fog. */
constexpr int32_t kPositionFloats = 4, kTextureFloats = 3, kColorFloats = 4, kFogFloats = 1;
/** The attribute counts of one overlay vertex. */
constexpr int32_t kOverlayPairFloats = 2;
/** The slots of the three vertex attributes of the overlay program. */
constexpr uint32_t kOverlayPosition = 0, kOverlayCoord = 1, kOverlayTint = 2;
/** The slots of the four vertex attributes of the draw program. */
constexpr uint32_t kDrawPosition = 0, kDrawTexture = 1, kDrawColor = 2, kDrawFog = 3;
/** The vertices of the strip quad of the display program. */
constexpr int32_t kQuadVertices = 4;
/** The units a field texture binds to. */
constexpr uint32_t kSecondUnit = 1;
/** The name the extension of the ES timer query has in the extension string. */
constexpr const char *kTimerExtension = "GL_EXT_disjoint_timer_query";
/** The largest blend constant, which GL clamps to. */
constexpr float kUnitFloat = 1.0f;
/** The bits of one texture name, which split a framebuffer cache key in two halves. */
constexpr unsigned kNameBits = 32;
/** The corners of a triangle, so a draw holds whole triangles. */
constexpr uint32_t kTriangleCorners = 3;
/** Nanoseconds the timer reports are used as they are. */
constexpr int32_t kTimerAvailable = 1;

/** Returns the version line a profile needs. */
const char *version_line(GlProfile profile) {
    return profile == GlProfile::Es30 ? "#version 300 es\n" : "#version 330 core\n";
}

/** Compiles one shader and fails fast with the driver log. */
uint32_t compile(const GlApi &gl, uint32_t kind, const char *source) {
    const uint32_t shader = gl.CreateShader(kind);
    const std::array<const char *, 2> parts{version_line(gl.profile), source};
    gl.ShaderSource(shader, int32_t(parts.size()), parts.data(), nullptr);
    gl.CompileShader(shader);
    int32_t ok = 0;
    gl.GetShaderiv(shader, kGlCompileStatus, &ok);
    if (!ok) {
        std::array<char, kLogBytes> log{};
        gl.GetShaderInfoLog(shader, kLogBytes - 1, nullptr, log.data());
        gl.DeleteShader(shader);
        throw std::runtime_error(std::string("Shader failed: ") + log.data());
    }
    return shader;
}

/** Links a vertex and a fragment source into a program and fails fast with the driver log. */
uint32_t link_program(const GlApi &gl, const char *vertex, const char *fragment) {
    const uint32_t vs = compile(gl, kGlVertexShader, vertex);
    const uint32_t fs = compile(gl, kGlFragmentShader, fragment);
    const uint32_t program = gl.CreateProgram();
    gl.AttachShader(program, vs);
    gl.AttachShader(program, fs);
    gl.LinkProgram(program);
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    int32_t ok = 0;
    gl.GetProgramiv(program, kGlLinkStatus, &ok);
    if (!ok) {
        std::array<char, kLogBytes> log{};
        gl.GetProgramInfoLog(program, kLogBytes - 1, nullptr, log.data());
        gl.DeleteProgram(program);
        throw std::runtime_error(std::string("Program failed: ") + log.data());
    }
    return program;
}

/** Sets the filter and clamped edges of the bound texture. */
void set_sampling(const GlApi &gl, int32_t filter) {
    gl.TexParameteri(kGlTexture2D, kGlTextureMinFilter, filter);
    gl.TexParameteri(kGlTexture2D, kGlTextureMagFilter, filter);
    gl.TexParameteri(kGlTexture2D, kGlTextureWrapS, int32_t(kGlClampToEdge));
    gl.TexParameteri(kGlTexture2D, kGlTextureWrapT, int32_t(kGlClampToEdge));
}

/** Maps a comparison onto the GL depth function. */
uint32_t gl_compare(GpuCompare c) {
    switch (c) {
    case GpuCompare::Never:
        return kGlNever;
    case GpuCompare::Always:
        return kGlAlways;
    case GpuCompare::Less:
        return kGlLess;
    case GpuCompare::LessEqual:
        return kGlLequal;
    case GpuCompare::Equal:
        return kGlEqual;
    case GpuCompare::GreaterEqual:
        return kGlGequal;
    case GpuCompare::Greater:
        return kGlGreater;
    case GpuCompare::NotEqual:
        return kGlNotequal;
    }
    return kGlAlways;
}

/** Maps a blend factor onto the GL one. */
uint32_t gl_factor(GpuBlendFactor f) {
    switch (f) {
    case GpuBlendFactor::Zero:
        return kGlZero;
    case GpuBlendFactor::One:
        return kGlOne;
    case GpuBlendFactor::SourceAlpha:
        return kGlSrcAlpha;
    case GpuBlendFactor::OneMinusSourceAlpha:
        return kGlOneMinusSrcAlpha;
    case GpuBlendFactor::DestinationAlpha:
        return kGlDstAlpha;
    case GpuBlendFactor::OneMinusDestinationAlpha:
        return kGlOneMinusDstAlpha;
    case GpuBlendFactor::Constant:
        return kGlConstantColor;
    case GpuBlendFactor::OneMinusConstant:
        return kGlOneMinusConstantColor;
    }
    return kGlOne;
}

/** Maps a blend equation onto the GL one. */
uint32_t gl_equation(GpuBlendEquation e) {
    switch (e) {
    case GpuBlendEquation::Add:
        return kGlFuncAdd;
    case GpuBlendEquation::Subtract:
        return kGlFuncSubtract;
    case GpuBlendEquation::ReverseSubtract:
        return kGlFuncReverseSubtract;
    }
    return kGlFuncAdd;
}

/** Tells whether two blends combine fragments the same way. */
bool same_blend(const GpuBlend &a, const GpuBlend &b) {
    return a.enabled == b.enabled && a.equation == b.equation && a.source == b.source &&
           a.destination == b.destination && a.constant == b.constant &&
           a.source_scale == b.source_scale;
}

/** Tells whether two pipelines run the same alpha test, depth test and color mask. */
bool same_tests(const GpuPipeline &a, const GpuPipeline &b) {
    return a.alpha_test.enabled == b.alpha_test.enabled &&
           a.alpha_test.compare == b.alpha_test.compare &&
           a.alpha_test.reference == b.alpha_test.reference && a.depth.test == b.depth.test &&
           a.depth.compare == b.depth.compare && a.depth.write == b.depth.write &&
           a.mask.r == b.mask.r && a.mask.g == b.mask.g && a.mask.b == b.mask.b &&
           a.mask.a == b.mask.a;
}

/** Tells whether two samplers read their texture the same way. */
bool same_sampler(const GpuSampler &s, const GpuSampler &t) {
    return s.texture == t.texture && s.linear == t.linear && s.mip_linear == t.mip_linear &&
           s.wrap_u == t.wrap_u && s.wrap_v == t.wrap_v && s.min_u == t.min_u &&
           s.max_u == t.max_u && s.min_v == t.min_v && s.max_v == t.max_v &&
           s.function == t.function && s.alpha_from_texture == t.alpha_from_texture &&
           s.lod_bias == t.lod_bias && s.uv_scale == t.uv_scale;
}

/** Tells whether two pipelines share the fog, the forced alpha bit and the scissor. */
bool same_fog_and_scissor(const GpuPipeline &a, const GpuPipeline &b) {
    return a.fog == b.fog && a.fog_color[0] == b.fog_color[0] && a.fog_color[1] == b.fog_color[1] &&
           a.fog_color[2] == b.fog_color[2] && a.force_alpha_bit == b.force_alpha_bit &&
           a.scissor.x == b.scissor.x && a.scissor.y == b.scissor.y && a.scissor.w == b.scissor.w &&
           a.scissor.h == b.scissor.h;
}

/** Tells whether two pipelines draw the same, so their neighbors merge into one call. */
bool same_pipeline(const GpuPipeline &a, const GpuPipeline &b) {
    return same_blend(a.blend, b.blend) && same_tests(a, b) && same_sampler(a.sampler, b.sampler) &&
           same_fog_and_scissor(a, b) && a.space == b.space && a.textured == b.textured;
}

/** Unpacks 0xAABBGGRR into four floats of 0 to 1. */
std::array<float, kVectorFloats> unpack_color(uint32_t px) {
    return {float(px & kChannelMax) / kChannelMaxFloat,
            float((px >> kGreenShiftBits) & kChannelMax) / kChannelMaxFloat,
            float((px >> kBlueShiftBits) & kChannelMax) / kChannelMaxFloat,
            float(px >> kAlphaShiftBits) / kChannelMaxFloat};
}

/** Packs the two texture names of a framebuffer into one cache key. */
uint64_t framebuffer_key(uint32_t color, uint32_t depth) {
    return (uint64_t(color) << kNameBits) | depth;
}
} // namespace

/** The GL end of the native overlay: one alpha blended program, a streamed vertex buffer, a white
 *  texel for quads without a texture and one GL texture per key. */
class GlOverlay final : public OverlayDevice {
  public:
    /** Builds the program, the buffers and the white texture. */
    explicit GlOverlay(const GlApi &api) : gl_(api) {
        program_ = link_program(gl_, kOverlayVertexSource, kOverlayFragmentSource);
        out_ = gl_.GetUniformLocation(program_, "u_out");
        field_ = gl_.GetUniformLocation(program_, "u_field");
        gl_.UseProgram(program_);
        gl_.Uniform1i(gl_.GetUniformLocation(program_, "atlas"), 0);
        gl_.GenVertexArrays(1, &vao_);
        gl_.GenBuffers(1, &vbo_);
        gl_.BindVertexArray(vao_);
        gl_.BindBuffer(kGlArrayBuffer, vbo_);
        const int32_t stride = int32_t(sizeof(OverlayVertex));
        attribute(kOverlayPosition, kOverlayPairFloats, stride, offsetof(OverlayVertex, x));
        attribute(kOverlayCoord, kOverlayPairFloats, stride, offsetof(OverlayVertex, u));
        attribute(kOverlayTint, kColorFloats, stride, offsetof(OverlayVertex, r));
        const uint32_t white = kOpaqueAlphaMask | kChannelMax | (kChannelMax << kGreenShiftBits) |
                               (kChannelMax << kBlueShiftBits);
        white_ = make_texture({1, 1}, &white, false);
    }
    /** Deletes the textures, the buffers and the program. */
    ~GlOverlay() override {
        for (const auto &[key, name] : textures_) {
            gl_.DeleteTextures(1, &name);
        }
        gl_.DeleteTextures(1, &white_);
        gl_.DeleteBuffers(1, &vbo_);
        gl_.DeleteVertexArrays(1, &vao_);
        gl_.DeleteProgram(program_);
    }
    GlOverlay(const GlOverlay &) = delete;
    GlOverlay &operator=(const GlOverlay &) = delete;
    /** Drops every name without deleting it, because the context is gone. */
    void forget() {
        textures_.clear();
        white_ = vbo_ = vao_ = program_ = 0;
    }
    /** Sets the state an overlay draw needs, with the output measured in pixels. */
    void begin(Size out) {
        gl_.UseProgram(program_);
        gl_.BindVertexArray(vao_);
        gl_.BindBuffer(kGlArrayBuffer, vbo_);
        gl_.Uniform4f(out_, float(out.w), float(out.h), 0.0f, 0.0f);
        gl_.ActiveTexture(kGlTexture0);
        gl_.Enable(kGlBlend);
        gl_.BlendEquationSeparate(kGlFuncAdd, kGlFuncAdd);
        gl_.BlendFuncSeparate(kGlSrcAlpha, kGlOneMinusSrcAlpha, kGlOne, kGlOneMinusSrcAlpha);
    }
    /** Restores the state the frame draw expects. */
    void end() {
        gl_.Disable(kGlBlend);
    }
    /** Says whether a texture is cached under the key. */
    bool has(uint64_t key) const override {
        return textures_.count(key) != 0;
    }
    /** Creates and caches a texture under the key. */
    bool upload(uint64_t key, Size size, const uint32_t *texels, bool linear) override {
        if (size.w <= 0 || size.h <= 0 || !texels) {
            return false;
        }
        textures_[key] = make_texture(size, texels, linear);
        return true;
    }
    /** Draws the triangles with the cached texture of the key, or the white texel for key 0. */
    void draw(uint64_t key, float field_spread, std::span<const OverlayVertex> vertices) override {
        uint32_t name = white_;
        if (key != 0) {
            const auto it = textures_.find(key);
            if (it == textures_.end()) {
                return;
            }
            name = it->second;
        }
        if (vertices.empty()) {
            return;
        }
        gl_.Uniform4f(field_, field_spread, 0.0f, 0.0f, 0.0f);
        gl_.BindTexture(kGlTexture2D, name);
        gl_.BufferData(kGlArrayBuffer, intptr_t(vertices.size_bytes()), vertices.data(),
                       kGlStreamDraw);
        gl_.DrawArrays(kGlTriangles, 0, int32_t(vertices.size()));
    }

  private:
    /** Points a vertex attribute at floats of the bound buffer. */
    void attribute(uint32_t slot, int32_t floats, int32_t stride, size_t offset) {
        gl_.EnableVertexAttribArray(slot);
        gl_.VertexAttribPointer(slot, floats, kGlFloat, 0, stride,
                                reinterpret_cast<const void *>(offset));
    }
    /** Creates a texture from 0xAABBGGRR texels. */
    uint32_t make_texture(Size size, const uint32_t *texels, bool linear) {
        uint32_t name = 0;
        gl_.GenTextures(1, &name);
        gl_.BindTexture(kGlTexture2D, name);
        set_sampling(gl_, int32_t(linear ? kGlLinear : kGlNearest));
        gl_.PixelStorei(kGlUnpackAlignment, int32_t(sizeof(uint32_t)));
        gl_.TexImage2D(kGlTexture2D, 0, int32_t(kGlRgba8), size.w, size.h, 0, kGlRgba,
                       kGlUnsignedByte, texels);
        return name;
    }

    const GlApi &gl_;
    uint32_t program_ = 0, vao_ = 0, vbo_ = 0, white_ = 0;
    int32_t out_ = -1, field_ = -1;
    std::unordered_map<uint64_t, uint32_t> textures_;
};

/** Builds the programs and buffers and the timer queries. */
GlDevice::GlDevice(const GlApi &api, GlHost host) : api_(api), host_(std::move(host)) {
    (void)api_.GetError();
    int32_t limit = 0;
    api_.GetIntegerv(kGlMaxTextureSize, &limit);
    max_size_ = limit;
    build_programs();
    overlay_ = std::make_unique<GlOverlay>(api_);
    const auto *extensions =
        api_.profile == GlProfile::Es30 ? api_.GetString(kGlExtensions) : nullptr;
    const bool listed = api_.profile == GlProfile::Core33 ||
                        (extensions && std::strstr(reinterpret_cast<const char *>(extensions),
                                                   kTimerExtension) != nullptr);
    timer_supported_ = api_.has_timer && listed;
    if (timer_supported_) {
        api_.GenQueries(2, queries_);
    }
    check("device start");
}

/** Deletes every object the device made. */
GlDevice::~GlDevice() {
    overlay_.reset();
    for (const auto &[name, t] : targets_) {
        api_.DeleteTextures(1, &t.color);
        if (t.depth) {
            api_.DeleteTextures(1, &t.depth);
        }
    }
    for (const auto &[name, t] : textures_) {
        api_.DeleteTextures(1, &t.name);
    }
    for (const auto &[key, fbo] : framebuffers_) {
        api_.DeleteFramebuffers(1, &fbo);
    }
    if (timer_supported_) {
        api_.DeleteQueries(2, queries_);
    }
    api_.DeleteProgram(programs_.draw);
    api_.DeleteProgram(programs_.display);
    api_.DeleteBuffers(1, &programs_.draw_vbo);
    api_.DeleteBuffers(1, &programs_.uniform_buffer);
    api_.DeleteVertexArrays(1, &programs_.draw_vao);
    api_.DeleteVertexArrays(1, &programs_.empty_vao);
}

/** Forgets every name, for a context that is already gone. */
void GlDevice::forget() {
    if (overlay_) {
        overlay_->forget();
    }
    overlay_.reset();
    targets_.clear();
    textures_.clear();
    framebuffers_.clear();
    programs_ = {};
    timer_supported_ = false;
}

/** Builds the draw program with its vertex layout and uniform block, and the display program. */
void GlDevice::build_programs() {
    programs_.draw = link_program(api_, kDrawVertexSource, kDrawFragmentSource);
    api_.UseProgram(programs_.draw);
    api_.Uniform1i(api_.GetUniformLocation(programs_.draw, "tex"), 0);
    const uint32_t block = api_.GetUniformBlockIndex(programs_.draw, "Draw");
    if (block == kGlInvalidIndex) {
        throw std::runtime_error("The draw program has no Draw block");
    }
    api_.UniformBlockBinding(programs_.draw, block, kUniformBinding);
    api_.GenBuffers(1, &programs_.uniform_buffer);
    api_.GenBuffers(1, &programs_.draw_vbo);
    api_.GenVertexArrays(1, &programs_.draw_vao);
    api_.GenVertexArrays(1, &programs_.empty_vao);
    api_.BindVertexArray(programs_.draw_vao);
    api_.BindBuffer(kGlArrayBuffer, programs_.draw_vbo);
    const int32_t stride = int32_t(sizeof(GpuVertex));
    const auto attribute = [&](uint32_t slot, int32_t floats, size_t offset) {
        api_.EnableVertexAttribArray(slot);
        api_.VertexAttribPointer(slot, floats, kGlFloat, 0, stride,
                                 reinterpret_cast<const void *>(offset));
    };
    attribute(kDrawPosition, kPositionFloats, offsetof(GpuVertex, x));
    attribute(kDrawTexture, kTextureFloats, offsetof(GpuVertex, s));
    attribute(kDrawColor, kColorFloats, offsetof(GpuVertex, r));
    attribute(kDrawFog, kFogFloats, offsetof(GpuVertex, fog));
    programs_.display = link_program(api_, kDisplayVertexSource, kDisplayFragmentSource);
    api_.UseProgram(programs_.display);
    api_.Uniform1i(api_.GetUniformLocation(programs_.display, "tex0"), 0);
    api_.Uniform1i(api_.GetUniformLocation(programs_.display, "tex1"), int32_t(kSecondUnit));
    programs_.dest = api_.GetUniformLocation(programs_.display, "u_dest");
    programs_.source = api_.GetUniformLocation(programs_.display, "u_src");
    programs_.output = api_.GetUniformLocation(programs_.display, "u_out");
    programs_.params = api_.GetUniformLocation(programs_.display, "u_params");
}

/** Fails fast with the GL error code. */
void GlDevice::check(const char *where) {
    const uint32_t error = api_.GetError();
    if (error != kGlNoError) {
        throw std::runtime_error(std::string("GL error ") + std::to_string(error) + " in " + where);
    }
}

/** Finds a target. */
GlDevice::Target &GlDevice::target(GpuTarget name) {
    const auto it = targets_.find(name);
    if (it == targets_.end()) {
        throw std::out_of_range("Unknown target " + std::to_string(name));
    }
    return it->second;
}

/** Finds a texture. */
GlDevice::Texture &GlDevice::texture(GpuTexture name) {
    const auto it = textures_.find(name);
    if (it == textures_.end()) {
        throw std::out_of_range("Unknown texture " + std::to_string(name));
    }
    return it->second;
}

/** Allocates zeroed storage for a color texture and an optional depth texture. */
GlDevice::Target GlDevice::make_target(Size size, bool with_depth) {
    if (size.w <= 0 || size.h <= 0) {
        throw std::invalid_argument("Target has no pixels");
    }
    if (size.w > max_size_ || size.h > max_size_) {
        throw std::length_error("TooLarge");
    }
    Target t;
    t.size = size;
    const size_t count = size_t(size.w) * size_t(size.h);
    const std::vector<uint32_t> zeros(count, 0u);
    api_.GenTextures(1, &t.color);
    api_.BindTexture(kGlTexture2D, t.color);
    set_sampling(api_, int32_t(kGlNearest));
    api_.PixelStorei(kGlUnpackAlignment, int32_t(sizeof(uint32_t)));
    api_.TexImage2D(kGlTexture2D, 0, int32_t(kGlRgba8), size.w, size.h, 0, kGlRgba, kGlUnsignedByte,
                    zeros.data());
    if (with_depth) {
        api_.GenTextures(1, &t.depth);
        api_.BindTexture(kGlTexture2D, t.depth);
        set_sampling(api_, int32_t(kGlNearest));
        api_.TexImage2D(kGlTexture2D, 0, int32_t(kGlDepthComponent32f), size.w, size.h, 0,
                        kGlDepthComponent, kGlFloat, zeros.data());
    }
    return t;
}

/** Builds a framebuffer over color and optional depth and fails fast when it is incomplete. */
uint32_t GlDevice::make_framebuffer(uint32_t color, uint32_t depth) {
    uint32_t fbo = 0;
    api_.GenFramebuffers(1, &fbo);
    api_.BindFramebuffer(kGlFramebuffer, fbo);
    api_.FramebufferTexture2D(kGlFramebuffer, kGlColorAttachment0, kGlTexture2D, color, 0);
    if (depth) {
        api_.FramebufferTexture2D(kGlFramebuffer, kGlDepthAttachment, kGlTexture2D, depth, 0);
    }
    if (api_.CheckFramebufferStatus(kGlFramebuffer) != kGlFramebufferComplete) {
        throw std::runtime_error("Framebuffer is incomplete");
    }
    return fbo;
}

/** Finds the cached framebuffer of a texture pair. */
uint32_t GlDevice::framebuffer_for(uint32_t color, uint32_t depth) {
    const uint64_t key = framebuffer_key(color, depth);
    const auto it = framebuffers_.find(key);
    if (it != framebuffers_.end()) {
        return it->second;
    }
    return framebuffers_[key] = make_framebuffer(color, depth);
}

/** Deletes a target and every cached framebuffer over its textures. */
void GlDevice::free_target(const Target &t) {
    for (auto it = framebuffers_.begin(); it != framebuffers_.end();) {
        const uint32_t color = uint32_t(it->first >> kNameBits);
        const uint32_t depth = uint32_t(it->first & std::numeric_limits<uint32_t>::max());
        if (color == t.color || (t.depth && depth == t.depth)) {
            api_.DeleteFramebuffers(1, &it->second);
            it = framebuffers_.erase(it);
        } else {
            ++it;
        }
    }
    api_.DeleteTextures(1, &t.color);
    if (t.depth) {
        api_.DeleteTextures(1, &t.depth);
    }
}

/** Creates a target under a new name. */
void GlDevice::create_target(const GpuCommand &c) {
    if (c.target == kNoGpuName || targets_.count(c.target)) {
        throw std::invalid_argument("Bad target create");
    }
    targets_.emplace(c.target, make_target(c.size, c.with_depth));
}

/** Reallocates a target and blits the overlapping content over. */
void GlDevice::resize_target(const GpuCommand &c) {
    Target &old = target(c.target);
    const Target fresh = make_target(c.size, old.depth != 0);
    const uint32_t read = make_framebuffer(old.color, old.depth);
    const uint32_t draw = make_framebuffer(fresh.color, fresh.depth);
    const int32_t w = std::min(old.size.w, fresh.size.w), h = std::min(old.size.h, fresh.size.h);
    api_.BindFramebuffer(kGlReadFramebuffer, read);
    api_.BindFramebuffer(kGlDrawFramebuffer, draw);
    api_.Disable(kGlScissorTest);
    const uint32_t mask = kGlColorBufferBit | (old.depth ? kGlDepthBufferBit : 0u);
    api_.BlitFramebuffer(0, 0, w, h, 0, 0, w, h, mask, kGlNearest);
    api_.DeleteFramebuffers(1, &read);
    api_.DeleteFramebuffers(1, &draw);
    free_target(old);
    old = fresh;
}

/** Creates a texture and allocates every mip level. */
void GlDevice::create_texture(const GpuCommand &c) {
    if (c.texture == kNoGpuName || textures_.count(c.texture) || c.levels == 0) {
        throw std::invalid_argument("Bad texture create");
    }
    if (c.size.w <= 0 || c.size.h <= 0 || c.size.w > max_size_ || c.size.h > max_size_) {
        throw std::length_error("TooLarge");
    }
    Texture t;
    t.size = c.size;
    t.levels = c.levels;
    api_.GenTextures(1, &t.name);
    api_.BindTexture(kGlTexture2D, t.name);
    set_sampling(api_, int32_t(kGlNearest));
    api_.TexParameteri(kGlTexture2D, kGlTextureBaseLevel, 0);
    api_.TexParameteri(kGlTexture2D, kGlTextureMaxLevel, int32_t(c.levels) - 1);
    for (uint32_t level = 0; level < c.levels; ++level) {
        api_.TexImage2D(kGlTexture2D, int32_t(level), int32_t(kGlRgba8),
                        std::max(1, c.size.w >> level), std::max(1, c.size.h >> level), 0, kGlRgba,
                        kGlUnsignedByte, nullptr);
    }
    textures_.emplace(c.texture, t);
}

/** Writes texels into one level of a texture. */
void GlDevice::upload_texture(const GpuCommand &c) {
    const Texture &t = texture(c.texture);
    const Size level_size{std::max(1, t.size.w >> c.level), std::max(1, t.size.h >> c.level)};
    if (c.level >= t.levels || c.rect.x < 0 || c.rect.y < 0 || c.rect.x + c.rect.w > level_size.w ||
        c.rect.y + c.rect.h > level_size.h ||
        c.texels.size() != size_t(c.rect.w) * size_t(c.rect.h)) {
        throw std::invalid_argument("Bad texture upload");
    }
    api_.BindTexture(kGlTexture2D, t.name);
    api_.PixelStorei(kGlUnpackAlignment, int32_t(sizeof(uint32_t)));
    api_.TexSubImage2D(kGlTexture2D, int32_t(c.level), c.rect.x, c.rect.y, c.rect.w, c.rect.h,
                       kGlRgba, kGlUnsignedByte, c.texels.data());
}

/** Writes guest pixels into a rectangle of a target, resized by nearest sampling. */
void GlDevice::upload_target(const GpuCommand &c) {
    const Target &t = target(c.target);
    const Size grid = c.size.w > 0 && c.size.h > 0 ? c.size : Size{c.rect.w, c.rect.h};
    if (c.rect.x < 0 || c.rect.y < 0 || c.rect.w <= 0 || c.rect.h <= 0 ||
        c.rect.x + c.rect.w > t.size.w || c.rect.y + c.rect.h > t.size.h ||
        c.texels.size() != size_t(grid.w) * size_t(grid.h)) {
        throw std::invalid_argument("Bad target upload");
    }
    std::vector<uint32_t> scaled;
    const uint32_t *pixels = c.texels.data();
    if (grid.w != c.rect.w || grid.h != c.rect.h) {
        scaled.resize(size_t(c.rect.w) * size_t(c.rect.h));
        for (int y = 0; y < c.rect.h; ++y) {
            const int sy = int(int64_t(y) * grid.h / c.rect.h);
            for (int x = 0; x < c.rect.w; ++x) {
                const int sx = int(int64_t(x) * grid.w / c.rect.w);
                scaled[size_t(y) * size_t(c.rect.w) + size_t(x)] =
                    c.texels[size_t(sy) * size_t(grid.w) + size_t(sx)];
            }
        }
        pixels = scaled.data();
    }
    api_.BindTexture(kGlTexture2D, t.color);
    api_.PixelStorei(kGlUnpackAlignment, int32_t(sizeof(uint32_t)));
    api_.TexSubImage2D(kGlTexture2D, 0, c.rect.x, c.rect.y, c.rect.w, c.rect.h, kGlRgba,
                       kGlUnsignedByte, pixels);
}

/** Copies a target region into the top left of a texture without leaving the GPU. */
void GlDevice::copy_to_texture(const GpuCommand &c) {
    const Target &t = target(c.target);
    const Texture &tex = texture(c.texture);
    if (c.rect.x < 0 || c.rect.y < 0 || c.rect.w <= 0 || c.rect.h <= 0 ||
        c.rect.x + c.rect.w > t.size.w || c.rect.y + c.rect.h > t.size.h || c.rect.w > tex.size.w ||
        c.rect.h > tex.size.h) {
        throw std::invalid_argument("Bad target copy");
    }
    api_.BindFramebuffer(kGlFramebuffer, framebuffer_for(t.color, 0));
    api_.BindTexture(kGlTexture2D, tex.name);
    api_.CopyTexSubImage2D(kGlTexture2D, 0, 0, 0, c.rect.x, c.rect.y, c.rect.w, c.rect.h);
}

/** Reads a target region into the waiting readback and wakes its thread. */
void GlDevice::read_back(const GpuCommand &c) {
    const Target &t = target(c.target);
    if (!c.readback || c.rect.x < 0 || c.rect.y < 0 || c.rect.w <= 0 || c.rect.h <= 0 ||
        c.rect.x + c.rect.w > t.size.w || c.rect.y + c.rect.h > t.size.h) {
        throw std::invalid_argument("Bad readback");
    }
    std::vector<uint32_t> pixels(size_t(c.rect.w) * size_t(c.rect.h));
    api_.BindFramebuffer(kGlFramebuffer, framebuffer_for(t.color, 0));
    api_.PixelStorei(kGlPackAlignment, int32_t(sizeof(uint32_t)));
    api_.ReadPixels(c.rect.x, c.rect.y, c.rect.w, c.rect.h, kGlRgba, kGlUnsignedByte,
                    pixels.data());
    const std::lock_guard guard(c.readback->lock);
    c.readback->pixels = std::move(pixels);
    c.readback->done = true;
    c.readback->ready.notify_all();
}

/** Sets scissor, depth, mask and blend for a pipeline. */
void GlDevice::apply_state(const GpuPipeline &p, Size size) {
    const Rect &s = p.scissor;
    if (s.w > 0 && s.h > 0) {
        api_.Enable(kGlScissorTest);
        api_.Scissor(s.x, s.y, s.w, s.h);
    } else {
        api_.Disable(kGlScissorTest);
        api_.Scissor(0, 0, size.w, size.h);
    }
    if (p.depth.test || p.depth.write) {
        api_.Enable(kGlDepthTest);
        api_.DepthFunc(gl_compare(p.depth.test ? p.depth.compare : GpuCompare::Always));
    } else {
        api_.Disable(kGlDepthTest);
    }
    api_.DepthMask(p.depth.write);
    api_.ColorMask(p.mask.r, p.mask.g, p.mask.b, p.mask.a);
    if (!p.blend.enabled) {
        api_.Disable(kGlBlend);
        return;
    }
    api_.Enable(kGlBlend);
    const float k = std::clamp(p.blend.constant, 0.0f, kUnitFloat);
    api_.BlendColor(k, k, k, k);
    api_.BlendEquationSeparate(gl_equation(p.blend.equation), kGlFuncAdd);
    api_.BlendFuncSeparate(gl_factor(p.blend.source), gl_factor(p.blend.destination), kGlOne,
                           kGlZero);
}

/** Fills the uniform block of a pipeline and uploads it. */
void GlDevice::upload_uniforms(const GpuPipeline &p, Size size, const Texture *tex) {
    const GpuSampler &s = p.sampler;
    const bool mip = tex && s.mip_linear && tex->levels > 1;
    const std::array<float, kUniformVectors * kVectorFloats> block{
        float(size.w),
        float(size.h),
        p.space == GpuSpace::Clip ? 1.0f : 0.0f,
        p.blend.enabled ? p.blend.source_scale : 1.0f,
        p.alpha_test.enabled ? 1.0f : 0.0f,
        float(p.alpha_test.compare),
        p.alpha_test.reference,
        p.force_alpha_bit ? 1.0f : 0.0f,
        p.textured ? 1.0f : 0.0f,
        float(s.function),
        s.alpha_from_texture ? 1.0f : 0.0f,
        s.lod_bias,
        float(s.wrap_u),
        float(s.wrap_v),
        s.uv_scale,
        s.linear ? 1.0f : 0.0f,
        float(s.min_u),
        float(s.max_u),
        float(s.min_v),
        float(s.max_v),
        p.fog_color[0],
        p.fog_color[1],
        p.fog_color[2],
        p.fog ? 1.0f : 0.0f,
        mip ? 1.0f : 0.0f,
        tex ? float(tex->levels) - 1.0f : 0.0f,
        0.0f,
        0.0f};
    api_.BindBuffer(kGlUniformBuffer, programs_.uniform_buffer);
    api_.BufferData(kGlUniformBuffer, intptr_t(sizeof block), block.data(), kGlDynamicDraw);
    api_.BindBufferBase(kGlUniformBuffer, kUniformBinding, programs_.uniform_buffer);
}

/** Sets everything a draw of the pipeline reads. */
void GlDevice::apply_pipeline(const GpuPipeline &p, Size size) {
    apply_state(p, size);
    const Texture *tex = p.textured ? &texture(p.sampler.texture) : nullptr;
    upload_uniforms(p, size, tex);
    if (tex) {
        api_.ActiveTexture(kGlTexture0);
        api_.BindTexture(kGlTexture2D, tex->name);
    }
}

/** Issues the draws of a pass in order, merging neighbors with one pipeline. */
void GlDevice::run_draws(const GpuPass &pass, Size size) {
    api_.UseProgram(programs_.draw);
    api_.BindVertexArray(programs_.draw_vao);
    const auto &draws = pass.draws;
    for (size_t i = 0; i < draws.size();) {
        const GpuPipeline &p = draws[i].pipeline;
        const uint32_t first = draws[i].first_vertex;
        uint32_t count = draws[i].vertex_count;
        size_t j = i + 1;
        while (j < draws.size() && same_pipeline(p, draws[j].pipeline) &&
               draws[j].first_vertex == first + count) {
            count += draws[j++].vertex_count;
        }
        if (size_t(first) + count > vertex_limit_ || count % kTriangleCorners != 0) {
            throw std::out_of_range("Draw leaves the vertices of its list");
        }
        if ((p.depth.test || p.depth.write) && pass.depth == kNoGpuName) {
            throw std::invalid_argument("Depth draw has no depth target");
        }
        apply_pipeline(p, size);
        api_.DrawArrays(kGlTriangles, int32_t(first), int32_t(count));
        i = j;
    }
}

/** Binds the target pair, clears what the pass asks and runs its draws. */
void GlDevice::run_pass(const GpuCommand &c) {
    const GpuPass &pass = c.pass;
    const Target &color = target(pass.color);
    const Target *depth = pass.depth != kNoGpuName ? &target(pass.depth) : nullptr;
    if (depth &&
        (!depth->depth || depth->size.w != color.size.w || depth->size.h != color.size.h)) {
        throw std::invalid_argument("Depth target does not match the color target");
    }
    api_.BindFramebuffer(kGlFramebuffer, framebuffer_for(color.color, depth ? depth->depth : 0));
    api_.Viewport(0, 0, color.size.w, color.size.h);
    api_.Disable(kGlScissorTest);
    api_.ColorMask(1, 1, 1, 1);
    api_.DepthMask(1);
    if (pass.clear_color) {
        const auto rgba = unpack_color(*pass.clear_color);
        api_.ClearBufferfv(kGlColor, 0, rgba.data());
    }
    if (pass.clear_depth && depth) {
        api_.ClearBufferfv(kGlDepth, 0, &*pass.clear_depth);
    }
    run_draws(pass, color.size);
}

/** Starts the GPU timer for the lists and the show of one present. */
void GlDevice::timer_begin() {
    if (!timer_supported_ || timer_open_) {
        return;
    }
    const int other = timer_slot_ ^ 1;
    if (query_pending_[other]) {
        int32_t available = 0;
        api_.GetQueryObjectiv(queries_[other], kGlQueryResultAvailable, &available);
        if (available == kTimerAvailable) {
            int32_t disjoint = 0;
            if (api_.profile == GlProfile::Es30) {
                api_.GetIntegerv(kGlGpuDisjoint, &disjoint);
            }
            uint64_t ns = 0;
            api_.GetQueryObjectui64v(queries_[other], kGlQueryResult, &ns);
            if (!disjoint) {
                gpu_ns_ = ns;
            }
            query_pending_[other] = false;
        }
    }
    api_.BeginQuery(kGlTimeElapsed, queries_[timer_slot_]);
    timer_open_ = true;
}

/** Ends the open timer query and flips to the other slot. */
void GlDevice::timer_end() {
    if (!timer_open_) {
        return;
    }
    api_.EndQuery(kGlTimeElapsed);
    query_pending_[timer_slot_] = true;
    timer_slot_ ^= 1;
    timer_open_ = false;
}

/** Runs each command of a list in order. */
void GlDevice::replay(GpuCommandList &list) {
    timer_begin();
    vertex_limit_ = list.vertices.size();
    if (!list.vertices.empty()) {
        api_.BindVertexArray(programs_.draw_vao);
        api_.BindBuffer(kGlArrayBuffer, programs_.draw_vbo);
        api_.BufferData(kGlArrayBuffer, intptr_t(list.vertices.size() * sizeof(GpuVertex)),
                        list.vertices.data(), kGlStreamDraw);
    }
    for (const auto &c : list.commands) {
        switch (c.kind) {
        case GpuCommand::Kind::CreateTarget:
            create_target(c);
            break;
        case GpuCommand::Kind::ResizeTarget:
            resize_target(c);
            break;
        case GpuCommand::Kind::DestroyTarget:
            free_target(target(c.target));
            targets_.erase(c.target);
            break;
        case GpuCommand::Kind::CreateTexture:
            create_texture(c);
            break;
        case GpuCommand::Kind::DestroyTexture:
            api_.DeleteTextures(1, &texture(c.texture).name);
            textures_.erase(c.texture);
            break;
        case GpuCommand::Kind::UploadTexture:
            upload_texture(c);
            break;
        case GpuCommand::Kind::UploadTarget:
            upload_target(c);
            break;
        case GpuCommand::Kind::CopyTargetToTexture:
            copy_to_texture(c);
            break;
        case GpuCommand::Kind::Pass:
            run_pass(c);
            break;
        case GpuCommand::Kind::Readback:
            read_back(c);
            break;
        }
    }
    check("replay");
}

/** Draws the display placed in dest, weaving a second field when the display has one. */
void GlDevice::draw_display(const GpuDisplay &display, Rect dest, const Presentation &placement,
                            Size out) {
    const Target &shown = target(display.target);
    const Target &other = display.other_field != kNoGpuName ? target(display.other_field) : shown;
    const Rect &src = display.source;
    if (src.x < 0 || src.y < 0 || src.w <= 0 || src.h <= 0 || src.x + src.w > shown.size.w ||
        src.y + src.h > shown.size.h) {
        throw std::invalid_argument("Display source leaves its target");
    }
    const int32_t filter = int32_t(placement.linear ? kGlLinear : kGlNearest);
    api_.UseProgram(programs_.display);
    api_.BindVertexArray(programs_.empty_vao);
    api_.ActiveTexture(kGlTexture0);
    api_.BindTexture(kGlTexture2D, shown.color);
    set_sampling(api_, filter);
    api_.ActiveTexture(kGlTexture0 + kSecondUnit);
    api_.BindTexture(kGlTexture2D, other.color);
    set_sampling(api_, filter);
    api_.Uniform4f(programs_.dest, float(dest.x), float(dest.y), float(dest.x + dest.w),
                   float(dest.y + dest.h));
    const float tw = float(shown.size.w), th = float(shown.size.h);
    api_.Uniform4f(programs_.source, float(src.x) / tw, float(src.y) / th,
                   float(src.x + src.w) / tw, float(src.y + src.h) / th);
    api_.Uniform4f(programs_.output, float(out.w), float(out.h), 0.0f, 0.0f);
    api_.Uniform4f(programs_.params, float(placement.brightness) / kChannelMaxFloat,
                   display.other_field != kNoGpuName ? 1.0f : 0.0f, float(display.parity & 1),
                   0.0f);
    api_.DrawArrays(kGlTriangleStrip, 0, kQuadVertices);
    api_.ActiveTexture(kGlTexture0);
}

/** Draws the display and the overlay into the window, ends the timer and swaps. */
void GlDevice::show(const GpuDisplay &display, Rect dest, Presentation placement,
                    const OverlayFrame *overlay) {
    timer_begin();
    const Size out = host_.output();
    api_.BindFramebuffer(kGlFramebuffer, 0);
    api_.Viewport(0, 0, out.w, out.h);
    api_.Disable(kGlScissorTest);
    api_.Disable(kGlDepthTest);
    api_.Disable(kGlBlend);
    api_.ColorMask(1, 1, 1, 1);
    const std::array<float, kVectorFloats> black{0.0f, 0.0f, 0.0f, 1.0f};
    api_.ClearBufferfv(kGlColor, 0, black.data());
    if (display.target != kNoGpuName && dest.w > 0 && dest.h > 0) {
        draw_display(display, dest, placement, out);
    }
    if (overlay && !overlay->empty() && dest.w > 0 && dest.h > 0) {
        overlay_->begin(out);
        OverlayPainter{*overlay_}.draw(*overlay, dest);
        overlay_->end();
    }
    check("show");
    timer_end();
    host_.swap();
}
} // namespace dfs::sys
