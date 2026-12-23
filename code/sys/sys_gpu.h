// SPDX-License-Identifier: GPL-3.0-or-later
/** The GPU seam of the host adapter: the pure data the GS decode records, the device that replays
 *  it, and the queue between the recording thread and the thread that owns the window. Pure data,
 *  no window, no GL header. */
#pragma once
#include "sys_public.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace dfs::sys {
/** Names a target the device owns. Zero is never a valid name. */
using GpuTarget = uint32_t;
/** Names a texture the device owns. Zero is never a valid name. */
using GpuTexture = uint32_t;
/** The name no object has. */
inline constexpr uint32_t kNoGpuName = 0;
/** The color channels of a fog color. */
inline constexpr int kFogChannels = 3;

/** How the device combines a fragment with the pixel under it. The renderer folds the GS formula
 *  (A - B) * C + D into these, and a scale above one goes into source_scale for the shader. */
enum class GpuBlendEquation : uint8_t { Add, Subtract, ReverseSubtract };
/** The weight a blend term takes from the fragment, the pixel under it or the constant. */
enum class GpuBlendFactor : uint8_t {
    Zero,
    One,
    SourceAlpha,
    OneMinusSourceAlpha,
    DestinationAlpha,
    OneMinusDestinationAlpha,
    Constant,
    OneMinusConstant
};
/** The blend of one draw. The constant is clamped to one by the device. */
struct GpuBlend {
    bool enabled = false;
    GpuBlendEquation equation = GpuBlendEquation::Add;
    GpuBlendFactor source = GpuBlendFactor::One, destination = GpuBlendFactor::Zero;
    float constant = 0;     /**< The FIX term over 128. */
    float source_scale = 1; /**< Multiplies the shader color before blending. */
};
/** The comparison of the alpha test and the depth test. */
enum class GpuCompare : uint8_t {
    Never,
    Always,
    Less,
    LessEqual,
    Equal,
    GreaterEqual,
    Greater,
    NotEqual
};
/** The alpha test as the shader runs it. A failing fragment is discarded. The reference is in the
 *  units of the fragment alpha, where the guest byte 128 is one. */
struct GpuAlphaTest {
    bool enabled = false;
    GpuCompare compare = GpuCompare::Always;
    float reference = 0;
};
/** Depth as the GS keeps it: a nearer pixel has the larger value. A write with the test off writes
 *  every fragment. */
struct GpuDepth {
    bool test = false;
    GpuCompare compare = GpuCompare::Always;
    bool write = false;
};
/** Which channels of the color target a draw writes. */
struct GpuColorMask {
    bool r = true, g = true, b = true, a = true;
};
/** How the texel and the fragment color combine, as the TEX0 TFX field of the GS sets it. Modulate
 *  multiplies, Decal replaces, and the highlights add the fragment alpha. */
enum class GpuTexFunction : uint8_t { Modulate, Decal, Highlight, Highlight2 };
/** CLAMP WMS and WMT. The region modes run in the shader with the min and max texel values. */
enum class GpuWrap : uint8_t { Repeat, Clamp, RegionClamp, RegionRepeat };
/** How a draw samples its texture. */
struct GpuSampler {
    GpuTexture texture = kNoGpuName;
    bool linear = false, mip_linear = false;
    GpuWrap wrap_u = GpuWrap::Repeat, wrap_v = GpuWrap::Repeat;
    int min_u = 0, max_u = 0, min_v = 0, max_v = 0;
    GpuTexFunction function = GpuTexFunction::Modulate;
    bool alpha_from_texture = true; /**< TCC. False takes the fragment alpha. */
    float lod_bias = 0;
    float uv_scale =
        1; /**< Texels per texture unit when the texture is a target at another scale. */
};
/** Target space is GS pixels times the target scale with w one. Clip space is x y z w for the
 *  native meshes, where the shader stores 1 minus z over w so nearer is larger. */
enum class GpuSpace : uint8_t { Target, Clip };
/** Everything the device needs to draw one run of triangles. */
struct GpuPipeline {
    GpuSpace space = GpuSpace::Target;
    GpuBlend blend;
    GpuAlphaTest alpha_test;
    GpuDepth depth;
    GpuColorMask mask;
    bool textured = false;
    GpuSampler sampler;
    bool fog = false;
    float fog_color[kFogChannels] = {0, 0, 0};
    bool force_alpha_bit = false; /**< FBA: the stored alpha has its top bit set. */
    Rect scissor{}; /**< In target pixels, x y and the pixel counts. Zero size means the
                         whole target. */
};
/** One corner of a triangle. Colors and alpha are in units where the guest byte 128 is one, and
 *  fog is the guest byte of 0 to 255. */
struct GpuVertex {
    float x, y, z, w;
    float s, t, q;
    float r, g, b, a;
    float fog;
};
/** Triangles in list order from the vertices of the list this draw belongs to. */
struct GpuDraw {
    GpuPipeline pipeline;
    uint32_t first_vertex = 0, vertex_count = 0;
};
/** One render pass into a color target and an optional depth target, cleared first when asked. */
struct GpuPass {
    GpuTarget color = kNoGpuName, depth = kNoGpuName;
    std::optional<uint32_t> clear_color; /**< 0xAABBGGRR. */
    std::optional<float> clear_depth;    /**< 0 to 1. */
    std::vector<GpuDraw> draws;
};
/** A pixel copy out of a target that the recording thread waits for. */
struct GpuReadback {
    Rect rect{};
    std::vector<uint32_t> pixels; /**< 0xAABBGGRR, rect.w by rect.h, filled by the device thread. */
    std::mutex lock;
    std::condition_variable ready;
    bool done = false;
};
/** One recorded unit of device work. The unused fields of a kind stay at their defaults. */
struct GpuCommand {
    /** What the command asks the device to do. */
    enum class Kind : uint8_t {
        CreateTarget,
        ResizeTarget,
        DestroyTarget,
        CreateTexture,
        DestroyTexture,
        UploadTexture,
        UploadTarget,
        CopyTargetToTexture,
        Pass,
        Readback
    } kind = Kind::Pass;
    GpuTarget target = kNoGpuName;
    GpuTexture texture = kNoGpuName;
    Size size{};             /**< Create and resize sizes, and the full size of a texture. For
                                  UploadTarget the size of the texels grid, zero for rect size. */
    Rect rect{};             /**< Upload and copy rectangles in target or texture pixels. */
    bool with_depth = false; /**< CreateTarget: a depth attachment comes with the color one. */
    uint32_t level = 0, levels = 1;
    std::vector<uint32_t> texels; /**< UploadTexture and UploadTarget pixels, 0xAABBGGRR. */
    std::shared_ptr<GpuReadback> readback;
    GpuPass pass;
};
/** Commands and the vertices their draws index, recorded in order on one thread. */
struct GpuCommandList {
    std::vector<GpuCommand> commands;
    std::vector<GpuVertex> vertices;
};
/** What a present shows: the target rectangle in target pixels, and a second target of the other
 *  field with the row parity of this one when the guest draws fields. */
struct GpuDisplay {
    GpuTarget target = kNoGpuName;
    Rect source{};
    GpuTarget other_field = kNoGpuName;
    int parity = 0;
    uint64_t field = 0;
};

/** The device that replays recorded command lists and shows a display. Every call belongs to the
 *  one thread that owns the window and the context. */
class GpuDevice {
  public:
    virtual ~GpuDevice() = default;
    /** Runs one list in order. Fails fast on an unknown name or a size past max_size. */
    virtual void replay(GpuCommandList &list) = 0;
    /** Draws the display into dest of the output, the overlay over it, and shows the result. */
    virtual void show(const GpuDisplay &display, Rect dest, Presentation placement,
                      const OverlayFrame *overlay) = 0;
    /** The largest side of a target or texture the device allows, in pixels. */
    virtual int max_size() const = 0;
    /** GPU time of the last show and the lists replayed before it. None without a timer. */
    virtual std::optional<uint64_t> last_gpu_ns() const = 0;
};
/** Queues a list from any thread. The device thread replays queued lists in order. */
void gpu_enqueue(GpuCommandList list);
/** Replays every queued list on the device. Device thread only. Returns how many lists ran. */
size_t gpu_service(GpuDevice &device);
/** Queues a readback and blocks until the device thread served it. Never the device thread. */
std::vector<uint32_t> gpu_readback(GpuTarget target, Rect rect);
/** Counts the lists queued and not yet replayed, for the telemetry and the tests. */
size_t gpu_pending();
/** The hook the GS queue calls while its producer waits, so a full ring or a drain services the
 *  device on desktop where the guest thread is the device thread. Installed once by the host. */
void set_gpu_wait_hook(void (*hook)());
/** Runs the wait hook when one is installed. The GS queue calls it while its producer waits. */
void gpu_run_wait_hook();
/** Installs the function that runs after every enqueue on the enqueuing thread, so a device thread
 *  that sleeps wakes for new work. Null removes it. */
void set_gpu_enqueue_hook(void (*hook)());
} // namespace dfs::sys
