// SPDX-License-Identifier: GPL-3.0-or-later
/** The one function table of the GL device. The host fills it from its own loader, so no system
 *  GL header is included on any platform and one device source serves OpenGL ES 3.0 and OpenGL
 *  3.3 core. Every constant the device uses is named here. */
#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>

namespace dfs::sys {
/** The context profile the host created, which picks the version line of the shaders. */
enum class GlProfile : uint8_t { Es30, Core33 };

/** The functions every profile has. Each row is the return type, the GL name without its prefix and
 *  the parameter list. */
#define DFS_GL_FUNCTIONS(X)                                                                        \
    X(void, Enable, (uint32_t))                                                                    \
    X(void, Disable, (uint32_t))                                                                   \
    X(void, Viewport, (int32_t, int32_t, int32_t, int32_t))                                        \
    X(void, Scissor, (int32_t, int32_t, int32_t, int32_t))                                         \
    X(void, ColorMask, (uint8_t, uint8_t, uint8_t, uint8_t))                                       \
    X(void, DepthMask, (uint8_t))                                                                  \
    X(void, DepthFunc, (uint32_t))                                                                 \
    X(void, BlendEquationSeparate, (uint32_t, uint32_t))                                           \
    X(void, BlendFuncSeparate, (uint32_t, uint32_t, uint32_t, uint32_t))                           \
    X(void, BlendColor, (float, float, float, float))                                              \
    X(void, ClearBufferfv, (uint32_t, int32_t, const float *))                                     \
    X(uint32_t, GetError, ())                                                                      \
    X(const uint8_t *, GetString, (uint32_t))                                                      \
    X(void, GetIntegerv, (uint32_t, int32_t *))                                                    \
    X(void, PixelStorei, (uint32_t, int32_t))                                                      \
    X(void, GenTextures, (int32_t, uint32_t *))                                                    \
    X(void, DeleteTextures, (int32_t, const uint32_t *))                                           \
    X(void, BindTexture, (uint32_t, uint32_t))                                                     \
    X(void, ActiveTexture, (uint32_t))                                                             \
    X(void, TexImage2D,                                                                            \
      (uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *))   \
    X(void, TexSubImage2D,                                                                         \
      (uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, const void *))   \
    X(void, TexParameteri, (uint32_t, uint32_t, int32_t))                                          \
    X(void, CopyTexSubImage2D,                                                                     \
      (uint32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t))                   \
    X(void, GenFramebuffers, (int32_t, uint32_t *))                                                \
    X(void, DeleteFramebuffers, (int32_t, const uint32_t *))                                       \
    X(void, BindFramebuffer, (uint32_t, uint32_t))                                                 \
    X(void, FramebufferTexture2D, (uint32_t, uint32_t, uint32_t, uint32_t, int32_t))               \
    X(uint32_t, CheckFramebufferStatus, (uint32_t))                                                \
    X(void, BlitFramebuffer,                                                                       \
      (int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, int32_t, uint32_t,           \
       uint32_t))                                                                                  \
    X(void, ReadPixels, (int32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, void *))          \
    X(uint32_t, CreateShader, (uint32_t))                                                          \
    X(void, ShaderSource, (uint32_t, int32_t, const char *const *, const int32_t *))               \
    X(void, CompileShader, (uint32_t))                                                             \
    X(void, GetShaderiv, (uint32_t, uint32_t, int32_t *))                                          \
    X(void, GetShaderInfoLog, (uint32_t, int32_t, int32_t *, char *))                              \
    X(void, DeleteShader, (uint32_t))                                                              \
    X(uint32_t, CreateProgram, ())                                                                 \
    X(void, AttachShader, (uint32_t, uint32_t))                                                    \
    X(void, BindAttribLocation, (uint32_t, uint32_t, const char *))                                \
    X(void, LinkProgram, (uint32_t))                                                               \
    X(void, GetProgramiv, (uint32_t, uint32_t, int32_t *))                                         \
    X(void, GetProgramInfoLog, (uint32_t, int32_t, int32_t *, char *))                             \
    X(void, DeleteProgram, (uint32_t))                                                             \
    X(void, UseProgram, (uint32_t))                                                                \
    X(int32_t, GetUniformLocation, (uint32_t, const char *))                                       \
    X(void, Uniform1i, (int32_t, int32_t))                                                         \
    X(void, Uniform1f, (int32_t, float))                                                           \
    X(void, Uniform4f, (int32_t, float, float, float, float))                                      \
    X(uint32_t, GetUniformBlockIndex, (uint32_t, const char *))                                    \
    X(void, UniformBlockBinding, (uint32_t, uint32_t, uint32_t))                                   \
    X(void, BindBufferBase, (uint32_t, uint32_t, uint32_t))                                        \
    X(void, GenBuffers, (int32_t, uint32_t *))                                                     \
    X(void, DeleteBuffers, (int32_t, const uint32_t *))                                            \
    X(void, BindBuffer, (uint32_t, uint32_t))                                                      \
    X(void, BufferData, (uint32_t, intptr_t, const void *, uint32_t))                              \
    X(void, BufferSubData, (uint32_t, intptr_t, intptr_t, const void *))                           \
    X(void, GenVertexArrays, (int32_t, uint32_t *))                                                \
    X(void, DeleteVertexArrays, (int32_t, const uint32_t *))                                       \
    X(void, BindVertexArray, (uint32_t))                                                           \
    X(void, EnableVertexAttribArray, (uint32_t))                                                   \
    X(void, VertexAttribPointer, (uint32_t, int32_t, uint32_t, uint8_t, int32_t, const void *))    \
    X(void, DrawArrays, (uint32_t, int32_t, int32_t))

/** The timer query functions, which only some drivers have. Each row is the return type, the core
 *  name and the parameter list. The ES form adds the EXT suffix. */
#define DFS_GL_TIMER_FUNCTIONS(X)                                                                  \
    X(void, GenQueries, (int32_t, uint32_t *))                                                     \
    X(void, DeleteQueries, (int32_t, const uint32_t *))                                            \
    X(void, BeginQuery, (uint32_t, uint32_t))                                                      \
    X(void, EndQuery, (uint32_t))                                                                  \
    X(void, GetQueryObjectiv, (uint32_t, uint32_t, int32_t *))                                     \
    X(void, GetQueryObjectui64v, (uint32_t, uint32_t, uint64_t *))

/** The host loader: a GL function name to its address, null when the context has none. */
using GlLoader = void *(*)(const char *);

/** Points a slot at a function the loader must have and fails fast naming the function. */
template <class Fn> void bind_required(Fn &slot, GlLoader loader, const std::string &name) {
    slot = reinterpret_cast<Fn>(loader(("gl" + name).c_str()));
    if (!slot) {
        throw std::runtime_error("Missing GL function gl" + name);
    }
}

/** Points a slot at a function by its core name, else by its EXT name, and tells if it was found.
 */
template <class Fn> bool bind_optional(Fn &slot, GlLoader loader, const std::string &name) {
    slot = reinterpret_cast<Fn>(loader(("gl" + name).c_str()));
    if (!slot) {
        slot = reinterpret_cast<Fn>(loader(("gl" + name + "EXT").c_str()));
    }
    return slot != nullptr;
}

/** Function pointers of one GL context, filled by the host loader. */
struct GlApi {
    // The rows of the function lists hold types and parameter lists, which no parenthesis can wrap.
    // NOLINTBEGIN(bugprone-macro-parentheses)
    // 32-bit Windows GL drivers export stdcall entry points, so a plain function pointer would
    // unbalance the stack on the first call. Every other target has one convention.
#if defined(_WIN32) && !defined(_WIN64)
#define DFS_GL_DECLARE(ret, name, params) ret(__stdcall *name) params = nullptr;
#else
#define DFS_GL_DECLARE(ret, name, params) ret(*name) params = nullptr;
#endif
    DFS_GL_FUNCTIONS(DFS_GL_DECLARE)
    DFS_GL_TIMER_FUNCTIONS(DFS_GL_DECLARE)
#undef DFS_GL_DECLARE
    // NOLINTEND(bugprone-macro-parentheses)
    GlProfile profile = GlProfile::Es30;
    bool has_timer = false; /**< Every timer function loaded and the driver offers the query. */

    /** Fills the table from a loader and fails fast naming the first missing function. The timer
     *  functions are optional and leave has_timer false when any is missing. */
    static GlApi load(GlLoader loader, GlProfile profile) {
        GlApi api;
        api.profile = profile;
#define DFS_GL_LOAD(ret, name, params) bind_required(api.name, loader, #name);
        DFS_GL_FUNCTIONS(DFS_GL_LOAD)
#undef DFS_GL_LOAD
        api.load_timer(loader);
        return api;
    }

  private:
    /** Loads the timer functions by their core name, else by the EXT name, and sets has_timer. */
    void load_timer(GlLoader loader) {
        bool all = true;
#define DFS_GL_LOAD_TIMER(ret, name, params) all = bind_optional(name, loader, #name) && all;
        DFS_GL_TIMER_FUNCTIONS(DFS_GL_LOAD_TIMER)
#undef DFS_GL_LOAD_TIMER
        has_timer = all;
    }
};

/** The GL error value that means no error. */
inline constexpr uint32_t kGlNoError = 0;
/** The binding points and formats the device names. */
inline constexpr uint32_t kGlTexture2D = 0x0DE1, kGlRgba = 0x1908, kGlRgba8 = 0x8058,
                          kGlUnsignedByte = 0x1401, kGlFloat = 0x1406, kGlDepthComponent = 0x1902,
                          kGlDepthComponent32f = 0x8CAC, kGlTriangles = 0x0004,
                          kGlTriangleStrip = 0x0005;
/** The sampler parameters and values. */
inline constexpr uint32_t kGlTextureMinFilter = 0x2801, kGlTextureMagFilter = 0x2800,
                          kGlTextureWrapS = 0x2802, kGlTextureWrapT = 0x2803,
                          kGlTextureBaseLevel = 0x813C, kGlTextureMaxLevel = 0x813D,
                          kGlNearest = 0x2600, kGlLinear = 0x2601, kGlClampToEdge = 0x812F,
                          kGlTexture0 = 0x84C0;
/** The framebuffer targets, attachments and status. */
inline constexpr uint32_t kGlFramebuffer = 0x8D40, kGlReadFramebuffer = 0x8CA8,
                          kGlDrawFramebuffer = 0x8CA9, kGlColorAttachment0 = 0x8CE0,
                          kGlDepthAttachment = 0x8D00, kGlFramebufferComplete = 0x8CD5,
                          kGlColorBufferBit = 0x4000, kGlDepthBufferBit = 0x0100, kGlColor = 0x1800,
                          kGlDepth = 0x1801;
/** The capabilities toggled per draw. */
inline constexpr uint32_t kGlScissorTest = 0x0C11, kGlDepthTest = 0x0B71, kGlBlend = 0x0BE2;
/** The blend equations and factors. */
inline constexpr uint32_t kGlFuncAdd = 0x8006, kGlFuncSubtract = 0x800A,
                          kGlFuncReverseSubtract = 0x800B, kGlZero = 0, kGlOne = 1,
                          kGlSrcAlpha = 0x0302, kGlOneMinusSrcAlpha = 0x0303, kGlDstAlpha = 0x0304,
                          kGlOneMinusDstAlpha = 0x0305, kGlConstantColor = 0x8001,
                          kGlOneMinusConstantColor = 0x8002;
/** The comparison functions of the depth test. */
inline constexpr uint32_t kGlNever = 0x0200, kGlLess = 0x0201, kGlEqual = 0x0202,
                          kGlLequal = 0x0203, kGlGreater = 0x0204, kGlNotequal = 0x0205,
                          kGlGequal = 0x0206, kGlAlways = 0x0207;
/** The shader kinds and the status queries. */
inline constexpr uint32_t kGlVertexShader = 0x8B31, kGlFragmentShader = 0x8B30,
                          kGlCompileStatus = 0x8B81, kGlLinkStatus = 0x8B82;
/** The buffer binding points and usages. */
inline constexpr uint32_t kGlArrayBuffer = 0x8892, kGlUniformBuffer = 0x8A11,
                          kGlStreamDraw = 0x88E0, kGlDynamicDraw = 0x88E8;
/** The pixel store parameters, the limits and the strings. */
inline constexpr uint32_t kGlUnpackAlignment = 0x0CF5, kGlPackAlignment = 0x0D05,
                          kGlMaxTextureSize = 0x0D33, kGlRenderer = 0x1F01, kGlVersion = 0x1F02,
                          kGlExtensions = 0x1F03;
/** The timer query target and results. */
inline constexpr uint32_t kGlTimeElapsed = 0x88BF, kGlQueryResult = 0x8866,
                          kGlQueryResultAvailable = 0x8867, kGlGpuDisjoint = 0x8FBB;
/** The value GetUniformBlockIndex returns for a missing block. */
inline constexpr uint32_t kGlInvalidIndex = 0xFFFFFFFFu;
} // namespace dfs::sys
