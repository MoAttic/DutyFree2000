// SPDX-License-Identifier: GPL-3.0-or-later
/** The GL device: OpenGL ES 3.0 or OpenGL 3.3 core through the GlApi table, one source for the
 *  desktop and the phone. It replays the recorded command lists and shows a display with the
 *  overlay over it. Every call belongs to the thread that owns the context. */
#pragma once
#include "sys_gl_api.h"
#include "sys_gpu.h"
#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace dfs::sys {
/** What the device asks of its host: the window size in pixels and the buffer swap. The window
 *  size is the drawable size, the one the device draws the display and the overlay into. */
struct GlHost {
    std::function<Size()> output;
    std::function<void()> swap;
};

class GlOverlay;

#ifdef __ANDROID__
/** The EGL context of the process, made current on the thread that builds it. The context lives
 *  until the process ends. The window surface comes and goes, and a one pixel pbuffer stands in
 *  while the window is away, so targets and textures survive a pause. */
class EglHost {
  public:
    /** Creates the display, the ES 3.0 context and the stand in surface, and loads the GL table.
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
    /** Swaps the window surface, and does nothing for the stand in. */
    void swap();
    /** The GL function table of the context. */
    const GlApi &api() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif

/** The GPU the guest renders on when a window is open. */
class GlDevice final : public GpuDevice {
  public:
    /** Builds the programs and buffers in the current context and fails fast when any step fails.
     */
    GlDevice(const GlApi &api, GlHost host);
    GlDevice(const GlDevice &) = delete;
    GlDevice &operator=(const GlDevice &) = delete;
    /** Deletes every GL object while the context is still current. */
    ~GlDevice() override;
    /** Runs one list in order and fails fast on an unknown name, a size past max_size or a GL
     *  error. */
    void replay(GpuCommandList &list) override;
    /** Draws the display into dest of the window, the overlay over it, and swaps. */
    void show(const GpuDisplay &display, Rect dest, Presentation placement,
              const OverlayFrame *overlay) override;
    /** The largest texture side the driver reports. */
    int max_size() const override {
        return max_size_;
    }
    /** GPU time of the last finished present, none when the driver has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return gpu_ns_;
    }
    /** Drops every name without deleting it, because the context is gone. */
    void forget();

  private:
    /** One render target: a color texture and an optional depth texture. */
    struct Target {
        uint32_t color = 0, depth = 0;
        Size size{};
    };
    /** One sampled texture and the mip levels it holds. */
    struct Texture {
        uint32_t name = 0;
        Size size{};
        uint32_t levels = 1;
    };
    /** The shader programs and the objects their draws read. */
    struct Programs {
        uint32_t draw = 0, display = 0;
        uint32_t draw_vao = 0, draw_vbo = 0, uniform_buffer = 0, empty_vao = 0;
        int32_t dest = -1, source = -1, output = -1, params = -1;
    };

    /** Builds the draw and display programs and their buffers. */
    void build_programs();
    /** Finds a target or fails fast. */
    Target &target(GpuTarget name);
    /** Finds a texture or fails fast. */
    Texture &texture(GpuTexture name);
    /** Allocates the color texture and the depth texture of a target. */
    Target make_target(Size size, bool with_depth);
    /** Deletes the GL objects of a target and the framebuffers that name them. */
    void free_target(const Target &t);
    /** Creates a framebuffer over the given textures and fails fast when it is incomplete. */
    uint32_t make_framebuffer(uint32_t color, uint32_t depth);
    /** Finds or builds the cached framebuffer of a color and depth texture pair. */
    uint32_t framebuffer_for(uint32_t color, uint32_t depth);
    /** Creates a target. */
    void create_target(const GpuCommand &c);
    /** Resizes a target and keeps the overlapping content. */
    void resize_target(const GpuCommand &c);
    /** Creates a texture and allocates its levels. */
    void create_texture(const GpuCommand &c);
    /** Writes texels into a texture level. */
    void upload_texture(const GpuCommand &c);
    /** Writes guest pixels into a target by nearest resize. */
    void upload_target(const GpuCommand &c);
    /** Copies a target region into the top left of a texture. */
    void copy_to_texture(const GpuCommand &c);
    /** Reads a target region back for a waiting thread. */
    void read_back(const GpuCommand &c);
    /** Runs the clears and the draws of a pass. */
    void run_pass(const GpuCommand &c);
    /** Issues the draws of a pass, merging neighbors that share a pipeline. */
    void run_draws(const GpuPass &pass, Size size);
    /** Sets the GL state and the uniform block of a pipeline. */
    void apply_pipeline(const GpuPipeline &p, Size size);
    /** Sets the blend, depth, mask and scissor state of a pipeline. */
    void apply_state(const GpuPipeline &p, Size size);
    /** Fills and uploads the uniform block of a pipeline and its texture. */
    void upload_uniforms(const GpuPipeline &p, Size size, const Texture *tex);
    /** Fails fast with the GL error code when the context reports one. */
    void check(const char *where);
    /** Starts the timer query of a present when none is open. */
    void timer_begin();
    /** Ends the open timer query. */
    void timer_end();
    /** Draws the display into dest of an output of the given size. */
    void draw_display(const GpuDisplay &display, Rect dest, const Presentation &placement,
                      Size out);

    const GlApi api_;
    GlHost host_;
    Programs programs_;
    std::map<GpuTarget, Target> targets_;
    std::map<GpuTexture, Texture> textures_;
    std::map<uint64_t, uint32_t> framebuffers_;
    std::unique_ptr<GlOverlay> overlay_;
    int max_size_ = 0;
    size_t vertex_limit_ = 0;
    bool timer_supported_ = false;
    bool timer_open_ = false;
    int timer_slot_ = 0;
    uint32_t queries_[2] = {0, 0};
    bool query_pending_[2] = {false, false};
    std::optional<uint64_t> gpu_ns_;
};

// Shader lines that several programs share, named once so no literal repeats.
#define DFS_GLSL_FLOAT "precision highp float;\n"
#define DFS_GLSL_SAMPLER "precision highp sampler2D;\n"
#define DFS_GLSL_MAIN "void main() {\n"
#define DFS_GLSL_COLOR_OUT "out vec4 o_color;\n"
#define DFS_GLSL_CLOSE_BRACE "    }\n"

/** The GLSL of the draw program, after a version line the device adds. */
inline constexpr const char *kDrawVertexSource = DFS_GLSL_FLOAT
    "layout(location = 0) in vec4 a_pos;\n"
    "layout(location = 1) in vec3 a_stq;\n"
    "layout(location = 2) in vec4 a_color;\n"
    "layout(location = 3) in float a_fog;\n"
    "layout(std140) uniform Draw {\n"
    "    vec4 frame;\n"
    "    vec4 test;\n"
    "    vec4 texmode;\n"
    "    vec4 wrapmode;\n"
    "    vec4 region;\n"
    "    vec4 fogc;\n"
    "    vec4 misc;\n"
    "};\n"
    "out vec3 v_stq;\n"
    "out vec4 v_color;\n"
    "out float v_fog;\n" DFS_GLSL_MAIN "    v_stq = a_stq;\n"
    "    v_color = a_color;\n"
    "    v_fog = a_fog;\n"
    "    if (frame.z < 0.5) {\n"
    "        gl_Position = vec4(a_pos.x / frame.x * 2.0 - 1.0, a_pos.y / frame.y * 2.0 - 1.0,\n"
    "                           a_pos.z * 2.0 - 1.0, 1.0);\n"
    "    } else {\n"
    "        gl_Position = vec4(a_pos.x, -a_pos.y, -a_pos.z, a_pos.w);\n" DFS_GLSL_CLOSE_BRACE
    "}\n";

/** The fragment half of the draw program. Colors and alpha are in units where 128 is one. */
inline constexpr const char *kDrawFragmentSource = DFS_GLSL_FLOAT
    "precision highp int;\n" DFS_GLSL_SAMPLER "layout(std140) uniform Draw {\n"
    "    vec4 frame;\n"
    "    vec4 test;\n"
    "    vec4 texmode;\n"
    "    vec4 wrapmode;\n"
    "    vec4 region;\n"
    "    vec4 fogc;\n"
    "    vec4 misc;\n"
    "};\n"
    "uniform sampler2D tex;\n"
    "in vec3 v_stq;\n"
    "in vec4 v_color;\n"
    "in float v_fog;\n" DFS_GLSL_COLOR_OUT "const float kUnit = 128.0 / 255.0;\n"
    "const float kLimit = 16777216.0;\n"
    "int floor_div(int a, int n) { return a >= 0 ? a / n : -((-a + n - 1) / n); }\n"
    "int wrap_axis(int i, int n, float mode, vec3 limits, int lod) {\n"
    "    int m = int(mode + 0.5);\n"
    "    if (m == 0) { return i - n * floor_div(i, n); }\n"
    "    if (m == 1) { return clamp(i, 0, n - 1); }\n"
    "    int lo = int(limits.x) >> lod, hi = int(limits.y) >> lod;\n"
    "    if (m == 2) {\n"
    "        lo = int(float(lo) * limits.z);\n"
    "        hi = int(float(hi + 1) * limits.z) - 1;\n"
    "        return clamp(i, clamp(lo, 0, n - 1), clamp(hi, 0, n - 1));\n" DFS_GLSL_CLOSE_BRACE
    "    return clamp((i & lo) | hi, 0, n - 1);\n"
    "}\n"
    "vec4 fetch_texel(ivec2 p, ivec2 size, int lod) {\n"
    "    ivec2 w = ivec2(wrap_axis(p.x, size.x, wrapmode.x, vec3(region.xy, wrapmode.z), lod),\n"
    "                    wrap_axis(p.y, size.y, wrapmode.y, vec3(region.zw, wrapmode.z), lod));\n"
    "    return texelFetch(tex, w, lod);\n"
    "}\n"
    "int pick_level(vec2 uv) {\n"
    "    if (misc.x < 0.5) { return 0; }\n"
    "    vec2 base = uv * vec2(textureSize(tex, 0));\n"
    "    float spread = max(dot(dFdx(base), dFdx(base)), dot(dFdy(base), dFdy(base)));\n"
    "    float l = 0.5 * log2(max(spread, 1e-8)) + texmode.w;\n"
    "    return clamp(int(l + 0.5), 0, int(misc.y));\n"
    "}\n"
    "vec4 sample_tex(vec2 uv) {\n"
    "    int lod = pick_level(uv);\n"
    "    ivec2 size = textureSize(tex, lod);\n"
    "    vec2 p = clamp(uv * vec2(size), -kLimit, kLimit);\n"
    "    if (wrapmode.w < 0.5) { return fetch_texel(ivec2(floor(p)), size, lod); }\n"
    "    vec2 b = p - 0.5;\n"
    "    ivec2 i0 = ivec2(floor(b));\n"
    "    vec2 f = b - vec2(i0);\n"
    "    vec4 top = mix(fetch_texel(i0, size, lod), fetch_texel(i0 + ivec2(1, 0), size, lod), "
    "f.x);\n"
    "    vec4 low = mix(fetch_texel(i0 + ivec2(0, 1), size, lod),\n"
    "                   fetch_texel(i0 + ivec2(1, 1), size, lod), f.x);\n"
    "    return mix(top, low, f.y);\n"
    "}\n"
    "bool alpha_passes(float a) {\n"
    "    int mode = int(test.y + 0.5);\n"
    "    if (mode == 0) { return false; }\n"
    "    if (mode == 1) { return true; }\n"
    "    if (mode == 2) { return a < test.z; }\n"
    "    if (mode == 3) { return a <= test.z; }\n"
    "    if (mode == 4) { return a == test.z; }\n"
    "    if (mode == 5) { return a >= test.z; }\n"
    "    if (mode == 6) { return a > test.z; }\n"
    "    return a != test.z;\n"
    "}\n"
    "vec4 apply_texture(vec4 base) {\n"
    "    float q = abs(v_stq.z) > 1e-12 ? v_stq.z : 1.0;\n"
    "    vec4 t = sample_tex(v_stq.xy / q);\n"
    "    float ta = t.a / kUnit;\n"
    "    bool tcc = texmode.z > 0.5;\n"
    "    int fn = int(texmode.y + 0.5);\n"
    "    if (fn == 0) { return vec4(t.rgb * v_color.rgb, tcc ? ta * v_color.a : v_color.a); }\n"
    "    if (fn == 1) { return vec4(t.rgb, tcc ? ta : v_color.a); }\n"
    "    vec3 lit = t.rgb * v_color.rgb + v_color.a * kUnit;\n"
    "    return vec4(lit, tcc ? (fn == 2 ? ta + v_color.a : ta) : v_color.a);\n"
    "}\n" DFS_GLSL_MAIN "    vec4 c = vec4(v_color.rgb * kUnit, v_color.a);\n"
    "    if (texmode.x > 0.5) { c = apply_texture(c); }\n"
    "    if (fogc.w > 0.5) { c.rgb = mix(fogc.rgb, c.rgb, clamp(v_fog / 255.0, 0.0, 1.0)); }\n"
    "    if (test.x > 0.5 && !alpha_passes(c.a)) { discard; }\n"
    "    if (test.w > 0.5) { c.a = 1.0; }\n"
    "    o_color = vec4(c.rgb * frame.w, clamp(c.a, 0.0, 1.0));\n"
    "}\n";

/** The vertex half of the display program: one strip quad placed in output pixels. */
inline constexpr const char *kDisplayVertexSource = DFS_GLSL_FLOAT
    "uniform vec4 u_dest;\n"
    "uniform vec4 u_src;\n"
    "uniform vec4 u_out;\n"
    "out vec2 v_uv;\n" DFS_GLSL_MAIN
    "    vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));\n"
    "    vec2 px = mix(u_dest.xy, u_dest.zw, corner);\n"
    "    gl_Position = vec4(px.x / u_out.x * 2.0 - 1.0, 1.0 - px.y / u_out.y * 2.0, 0.0, 1.0);\n"
    "    v_uv = mix(u_src.xy, u_src.zw, corner);\n"
    "}\n";

/** The fragment half of the display program: one field, or two woven by row parity. */
inline constexpr const char *kDisplayFragmentSource = DFS_GLSL_FLOAT DFS_GLSL_SAMPLER
    "uniform sampler2D tex0;\n"
    "uniform sampler2D tex1;\n"
    "uniform vec4 u_params;\n"
    "in vec2 v_uv;\n" DFS_GLSL_COLOR_OUT DFS_GLSL_MAIN "    vec4 c = texture(tex0, v_uv);\n"
    "    if (u_params.y > 0.5) {\n"
    "        int row = int(floor(v_uv.y * float(textureSize(tex0, 0).y)));\n"
    "        if ((row & 1) != int(u_params.z)) { c = texture(tex1, v_uv); }\n" DFS_GLSL_CLOSE_BRACE
    "    o_color = vec4(c.rgb * u_params.x, 1.0);\n"
    "}\n";

/** The vertex half of the overlay program: pixel positions to clip space. */
inline constexpr const char *kOverlayVertexSource = DFS_GLSL_FLOAT
    "layout(location = 0) in vec2 a_pos;\n"
    "layout(location = 1) in vec2 a_uv;\n"
    "layout(location = 2) in vec4 a_tint;\n"
    "uniform vec4 u_out;\n"
    "out vec2 v_uv;\n"
    "out vec4 v_tint;\n" DFS_GLSL_MAIN "    v_uv = a_uv;\n"
    "    v_tint = a_tint;\n"
    "    gl_Position = vec4(a_pos.x / u_out.x * 2.0 - 1.0, 1.0 - a_pos.y / u_out.y * 2.0, 0.0, "
    "1.0);\n"
    "}\n";

/** The fragment half of the overlay program: the atlas texel times the vertex tint. The x of
 * u_field is the spread of a distance field in texels, and then the alpha becomes a one pixel wide
 * edge at the distance 128. */
inline constexpr const char *kOverlayFragmentSource = DFS_GLSL_FLOAT DFS_GLSL_SAMPLER
    "uniform sampler2D atlas;\n"
    "uniform vec4 u_field;\n"
    "in vec2 v_uv;\n"
    "in vec4 v_tint;\n" DFS_GLSL_COLOR_OUT DFS_GLSL_MAIN "    vec4 c = texture(atlas, v_uv);\n"
    "    vec2 step_uv = fwidth(v_uv * vec2(textureSize(atlas, 0)));\n"
    "    if (u_field.x > 0.0) {\n"
    "        float range = 2.0 * u_field.x / max(max(step_uv.x, step_uv.y), 0.0001);\n"
    "        c.a = clamp((c.a - 128.0 / 255.0) * max(range, 1.0) + 0.5, 0.0, 1.0);\n"
    "    }\n"
    "    o_color = c * v_tint;\n"
    "}\n";
} // namespace dfs::sys
