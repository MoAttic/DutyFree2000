// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_tiny_bench.h"
#include "sys/sys_overlay.h"
#include "sys/sys_software.h"
#include <array>
#include <exception>
#include <span>
#include <stdexcept>
#include <vector>
extern "C" {
#include <motech/profiler.h>
#include <pixels.h>
}

namespace df {
namespace {
using dfs::sys::GpuList;
using dfs::sys::kConsoleFrameHeight;
using dfs::sys::kConsoleFrameWidth;
using dfs::sys::Size;

/** The names of the target and of the two textures on the device. */
constexpr uint32_t kTarget = 1, kWallTexture = 1, kSpriteTexture = 2;
constexpr int kWallSide = 128, kSpriteSide = 64;
constexpr uint32_t kWallLevels = 5;
/** A PS2 color of 128 stands for one. */
constexpr float kPs2One = 128.0f / 255.0f;
constexpr uint32_t kAllChannels = 0xFu;
constexpr uint32_t kOpaque = 0xFF000000u;
constexpr uint32_t kSkyColor = 0xFF402818u;

/** The hall: how many rings of walls lie ahead, how each wall of a ring is cut, and its sides. */
constexpr int kRings = 28, kWallCuts = 6;
constexpr float kRingDepth = 2.0f, kHalfWidth = 3.0f, kHalfHeight = 2.0f;
/** The frames the camera takes for one ring. */
constexpr uint32_t kRingFrames = 24;
/** The boxes that stand for the characters and how each face is cut. */
constexpr int kFigures = 10, kFaceCuts = 5, kFaces = 6;
/** The see through quads of smoke and light, and the letters of the HUD. */
constexpr int kSparks = 48, kLetters = 72;
constexpr float kNear = 0.2f, kFar = 80.0f;
/** The focal length over half the height, and over half the width of a 4 by 3 picture. */
constexpr float kFocalY = 1.4f, kFocalX = kFocalY * 0.75f;
/** The corners of a quad. */
constexpr size_t kQuadCorners = 4;
/** The fog the hall fades into. */
constexpr float kFogRed = 0.1f, kFogGreen = 0.16f, kFogBlue = 0.25f;
/** The light on the floor of every other ring, and the share of it that reaches the ceiling. */
constexpr float kDimLight = 0.8f, kCeilingShare = 0.7f;
/** How far apart in frames the figures walk, where the first one stands and the gap between two. */
constexpr uint32_t kFigureFrames = 37;
constexpr float kFirstFigure = 3.0f, kFigureGap = 2.2f;
/** The seeds of the sparks and of the wall. */
constexpr uint32_t kSparkSeed = 77, kWallSeed = 5;
/** The darkest gray of the wall and how many grays it has. */
constexpr uint32_t kWallDarkest = 80, kWallGrays = 96;
/** Where each channel of a texel starts. */
constexpr uint32_t kGreenShift = 8, kBlueShift = 16, kAlphaShift = 24;
/** The PS2 alpha that stands for one, and the color of a spark. */
constexpr int kPs2Alpha = 128;
constexpr uint32_t kSparkColor = 0x0060A0C0u;

/** A point of the scene, with z ahead of the camera. */
struct Point {
    float x, y, z;
};

/** The pseudo random numbers of the scene, the same on every host. */
class Numbers {
  public:
    explicit Numbers(uint32_t seed) : state_(seed) {}
    /** The next number below a limit. */
    uint32_t below(uint32_t limit) {
        constexpr uint32_t kFactor = 1664525u, kStep = 1013904223u;
        constexpr int kHighBits = 16;
        state_ = state_ * kFactor + kStep;
        return (state_ >> kHighBits) % limit;
    }
    /** The next number from 0 to 1. */
    float unit() {
        constexpr uint32_t kSteps = 4096;
        return float(below(kSteps)) / float(kSteps);
    }

  private:
    uint32_t state_;
};

/** A corner seen through the camera, in clip space. */
MoTechGpuVertex seen(Point p, float s, float t, float light) {
    MoTechGpuVertex v{};
    v.x = p.x * kFocalX;
    v.y = p.y * kFocalY;
    v.z = (p.z - kNear) * kFar / (kFar - kNear);
    v.w = p.z;
    v.s = s;
    v.t = t;
    v.q = 1.0f;
    v.r = v.g = v.b = light;
    v.a = 1.0f;
    v.fog = 1.0f - p.z / kFar;
    return v;
}

/** One draw state with the vertices that use it. */
struct Batch {
    MoTechGpuPipeline pipeline{};
    std::vector<MoTechGpuVertex> vertices;

    /** Adds a quad given by four corners that go around. */
    void quad(const std::array<MoTechGpuVertex, kQuadCorners> &c) {
        const auto &[a, b, d, e] = c;
        vertices.insert(vertices.end(), {a, b, d, a, d, e});
    }
};

/** The pipeline every draw of the scene starts from. */
MoTechGpuPipeline textured(uint32_t texture) {
    MoTechGpuPipeline p{};
    p.one = kPs2One;
    p.color_mask = kAllChannels;
    p.textured = 1;
    p.blend.source_scale = 1.0f;
    p.sampler.texture = texture;
    p.sampler.linear = 1;
    p.sampler.alpha_from_texture = 1;
    p.sampler.uv_scale = 1.0f;
    return p;
}

/** A face from a corner along two edges, cut into quads. */
struct Face {
    Point corner, across, down;
    float light;
};

/** The point of a face at a share of its two edges. */
Point on_face(const Face &f, float u, float v) {
    return {f.corner.x + f.across.x * u + f.down.x * v, f.corner.y + f.across.y * u + f.down.y * v,
            f.corner.z + f.across.z * u + f.down.z * v};
}

/** Adds a face cut into quads, with the texture once over each. */
void add_face(Batch &batch, const Face &face, int cuts) {
    const float step = 1.0f / float(cuts);
    for (int row = 0; row < cuts; ++row) {
        for (int column = 0; column < cuts; ++column) {
            const float u = float(column) * step, v = float(row) * step;
            batch.quad({seen(on_face(face, u, v), 0.0f, 0.0f, face.light),
                        seen(on_face(face, u + step, v), 1.0f, 0.0f, face.light),
                        seen(on_face(face, u + step, v + step), 1.0f, 1.0f, face.light),
                        seen(on_face(face, u, v + step), 0.0f, 1.0f, face.light)});
        }
    }
}

/** The four walls of every ring ahead of the camera. */
Batch hall(uint32_t frame) {
    Batch batch{textured(kWallTexture), {}};
    MoTechGpuPipeline &p = batch.pipeline;
    p.space = MOTECH_GPU_SPACE_CLIP;
    p.depth_test = p.depth_write = 1;
    p.depth_compare = MOTECH_GPU_COMPARE_GREATER_EQUAL;
    p.sampler.mip_linear = 1;
    p.fog = 1;
    p.fog_color[0] = kFogRed;
    p.fog_color[1] = kFogGreen;
    p.fog_color[2] = kFogBlue;
    const float moved = float(frame % kRingFrames) * kRingDepth / float(kRingFrames);
    for (int ring = 1; ring <= kRings; ++ring) {
        const float z = float(ring) * kRingDepth - moved;
        const Point ahead{0.0f, 0.0f, kRingDepth};
        const float w = 2.0f * kHalfWidth, h = 2.0f * kHalfHeight;
        const float light = ring % 2 == 0 ? 1.0f : kDimLight;
        add_face(batch, {{-kHalfWidth, -kHalfHeight, z}, {w, 0, 0}, ahead, light}, kWallCuts);
        add_face(batch, {{-kHalfWidth, kHalfHeight, z}, {w, 0, 0}, ahead, light * kCeilingShare},
                 kWallCuts);
        add_face(batch, {{-kHalfWidth, -kHalfHeight, z}, {0, h, 0}, ahead, light}, kWallCuts);
        add_face(batch, {{kHalfWidth, -kHalfHeight, z}, {0, h, 0}, ahead, light}, kWallCuts);
    }
    return batch;
}

/** The boxes that walk through the hall from side to side. */
Batch figures(uint32_t frame) {
    Batch batch{textured(kWallTexture), {}};
    MoTechGpuPipeline &p = batch.pipeline;
    p.space = MOTECH_GPU_SPACE_CLIP;
    p.depth_test = p.depth_write = 1;
    p.depth_compare = MOTECH_GPU_COMPARE_GREATER_EQUAL;
    constexpr uint32_t kWalk = 120;
    constexpr float kSide = 0.7f, kTall = 1.7f;
    for (int i = 0; i < kFigures; ++i) {
        const uint32_t step = (frame + uint32_t(i) * kFigureFrames) % (2u * kWalk);
        const float share = float(step < kWalk ? step : 2u * kWalk - step) / float(kWalk);
        const Point at{(share * 2.0f - 1.0f) * (kHalfWidth - kSide), -kHalfHeight,
                       kFirstFigure + kFigureGap * float(i)};
        const Point across{kSide, 0, 0}, up{0, kTall, 0}, back{0, 0, kSide};
        const Point far_corner{at.x, at.y, at.z + kSide};
        const Face sides[kFaces] = {
            {at, across, up, 1.0f},   {far_corner, across, up, 0.4f},
            {at, back, up, 0.6f},     {{at.x + kSide, at.y, at.z}, back, up, 0.7f},
            {at, across, back, 0.3f}, {{at.x, at.y + kTall, at.z}, across, back, 0.9f}};
        for (const Face &side : sides) {
            add_face(batch, side, kFaceCuts);
        }
    }
    return batch;
}

/** A corner in target pixels. */
MoTechGpuVertex placed(float x, float y, float s, float t, float alpha) {
    MoTechGpuVertex v{};
    v.x = x;
    v.y = y;
    v.w = v.q = 1.0f;
    v.s = s;
    v.t = t;
    v.r = v.g = v.b = 1.0f;
    v.a = alpha;
    return v;
}

/** A square of target pixels with the whole texture on it. */
void add_square(Batch &batch, float x, float y, float side, float alpha) {
    batch.quad({placed(x, y, 0.0f, 0.0f, alpha), placed(x + side, y, 1.0f, 0.0f, alpha),
                placed(x + side, y + side, 1.0f, 1.0f, alpha),
                placed(x, y + side, 0.0f, 1.0f, alpha)});
}

/** The light that is added to the picture and drifts up. */
Batch sparks(uint32_t frame, float scale) {
    Batch batch{textured(kSpriteTexture), {}};
    batch.pipeline.blend.enabled = 1;
    batch.pipeline.blend.source = MOTECH_GPU_FACTOR_SOURCE_ALPHA;
    batch.pipeline.blend.destination = MOTECH_GPU_FACTOR_ONE;
    Numbers numbers(kSparkSeed);
    constexpr float kSmallest = 12.0f, kSpread = 52.0f;
    for (int i = 0; i < kSparks; ++i) {
        const float side = kSmallest + kSpread * numbers.unit();
        const float x = numbers.unit() * float(kConsoleFrameWidth);
        const uint32_t start = numbers.below(uint32_t(kConsoleFrameHeight));
        const auto y =
            float((start + uint32_t(kConsoleFrameHeight) - frame % uint32_t(kConsoleFrameHeight)) %
                  uint32_t(kConsoleFrameHeight));
        add_square(batch, x * scale, y * scale, side * scale, 0.5f);
    }
    return batch;
}

/** The letters of the HUD, cut out by the alpha test. */
Batch letters(float scale) {
    Batch batch{textured(kSpriteTexture), {}};
    batch.pipeline.alpha_test = 1;
    batch.pipeline.alpha_compare = MOTECH_GPU_COMPARE_GREATER;
    batch.pipeline.alpha_reference = 0.5f;
    constexpr int kRow = 36;
    constexpr float kSide = 16.0f, kLeft = 24.0f, kTop = 20.0f, kBelow = 380.0f;
    for (int i = 0; i < kLetters; ++i) {
        const float x = kLeft + kSide * float(i % kRow);
        add_square(batch, x * scale, (i < kRow ? kTop : kBelow) * scale, kSide * scale, 1.0f);
    }
    return batch;
}

/** Makes the target and uploads the textures. */
GpuList first_list(Size target) {
    GpuList list;
    list.create_target(kTarget, target, true);
    list.create_texture(kWallTexture, {kWallSide, kWallSide}, kWallLevels);
    Numbers numbers(kWallSeed);
    for (uint32_t level = 0; level < kWallLevels; ++level) {
        const int side = kWallSide >> level;
        std::vector<uint32_t> pixels(size_t(side) * size_t(side));
        for (uint32_t &pixel : pixels) {
            const uint32_t gray = kWallDarkest + numbers.below(kWallGrays);
            pixel = kOpaque | gray << kBlueShift | gray << kGreenShift | gray;
        }
        list.upload_texture(kWallTexture, level, {side, side}, std::move(pixels));
    }
    std::vector<uint32_t> sprite(size_t(kSpriteSide) * size_t(kSpriteSide));
    for (int y = 0; y < kSpriteSide; ++y) {
        for (int x = 0; x < kSpriteSide; ++x) {
            const int dx = 2 * x + 1 - kSpriteSide, dy = 2 * y + 1 - kSpriteSide;
            const int faded = (dx * dx + dy * dy) * kPs2Alpha / (kSpriteSide * kSpriteSide);
            const auto alpha = uint32_t(faded < kPs2Alpha ? kPs2Alpha - faded : 0);
            sprite[size_t(y) * size_t(kSpriteSide) + size_t(x)] =
                alpha << kAlphaShift | kSparkColor;
        }
    }
    list.create_texture(kSpriteTexture, {kSpriteSide, kSpriteSide}, 1);
    list.upload_texture(kSpriteTexture, 0, {kSpriteSide, kSpriteSide}, std::move(sprite));
    return list;
}

/** Records a frame and returns its triangles. */
uint64_t record_frame(GpuList &list, uint32_t frame, float scale) {
    std::vector<MoTechGpuDraw> draws;
    uint64_t vertices = 0;
    for (const Batch &batch : {hall(frame), figures(frame), sparks(frame, scale), letters(scale)}) {
        draws.push_back(
            {batch.pipeline, list.add_vertices(batch.vertices), uint32_t(batch.vertices.size())});
        vertices += batch.vertices.size();
    }
    MoTechGpuPassCommand pass{};
    pass.color = pass.depth = kTarget;
    pass.clears_color = pass.clears_depth = 1;
    pass.clear_color = kSkyColor;
    list.pass(pass, draws);
    constexpr uint64_t kTriangleCorners = 3;
    return vertices / kTriangleCorners;
}
/** The scene on the software device, as the harness draws it frame by frame. */
class Hall {
  public:
    /** Makes the device and queues the target and the textures. */
    Hall(const TinyBench &bench, const MoTechTinyHost &host)
        : host_(host), output_(bench.output), scale_(dfs::sys::percent_scale(bench.scale_percent)),
          device_([this](std::span<const uint32_t> pixels, Size) { shown_ = pixels; },
                  bench.threads) {
        const Size target{int(scale_.edge(kConsoleFrameWidth)),
                          int(scale_.edge(kConsoleFrameHeight))};
        dfs::sys::gpu_enqueue(first_list(target));
        display_.target = kTarget;
        display_.source = {0, 0, target.w, target.h};
        display_.target_width = target.w;
        display_.rows = kConsoleFrameHeight;
        placement_.linear = true;
    }

    /** The callbacks of the harness. A software device has no GPU time. */
    MoTechTinyScene callbacks() {
        MoTechTinyScene scene{};
        scene.self = this;
        scene.draw = [](void *self, uint32_t frame) {
            return static_cast<Hall *>(self)->draw(frame);
        };
        scene.triangles = [](void *self) { return static_cast<Hall *>(self)->triangles_; };
        scene.frame_ns = [](void *self) { return static_cast<Hall *>(self)->frame_ns_; };
        return scene;
    }

    /** The sink of the harness, which takes the last picture into the hash. */
    MoTechTinySink sink() {
        const auto take = [](void *self, const uint32_t *pixels, uint32_t width, uint32_t height) {
            auto &hash = static_cast<Hall *>(self)->pictures_;
            hash = motech_pixels_hash(hash, pixels, size_t(width) * height);
            return true;
        };
        return {take, this};
    }

    /** The hash over the first and the last picture. */
    uint64_t pictures() const {
        return pictures_;
    }

    /** Throws what a frame threw, which must not pass through the C frames of the harness. */
    void rethrow() const {
        if (error_) {
            std::rethrow_exception(error_);
        }
    }

  private:
    /** Draws and shows one frame. Returns null when it failed. */
    const uint32_t *draw(uint32_t frame) noexcept {
        try {
            GpuList list = dfs::sys::gpu_take_list();
            triangles_ = record_frame(list, frame, scale_.factor());
            dfs::sys::gpu_enqueue(std::move(list));
            (void)dfs::sys::gpu_service(device_.api());
            device_.show(display_, output_, placement_, nullptr);
            const uint64_t at = host_.now_ns();
            frame_ns_ = at - shown_at_;
            shown_at_ = at;
            if (frame == 0) {
                pictures_ = motech_pixels_hash(0, shown_.data(), shown_.size());
            }
            MOTECH_PROFILE_FRAME_END();
            return shown_.data();
        } catch (...) {
            error_ = std::current_exception();
            return nullptr;
        }
    }

    const MoTechTinyHost &host_;
    Size output_;
    dfs::sys::Scale scale_;
    std::span<const uint32_t> shown_;
    dfs::sys::SoftwareDevice device_;
    dfs::sys::GpuDisplay display_;
    dfs::sys::Presentation placement_;
    std::exception_ptr error_;
    uint64_t shown_at_ = 0, frame_ns_ = 0, pictures_ = 0;
    size_t triangles_ = 0;
};
} // namespace

MoTechTinyResult run_tiny_bench(const TinyBench &bench, const MoTechTinyHost &host) {
    const bool sized = bench.output.w > 0 && bench.output.h > 0 && bench.scale_percent > 0;
    // A frame time runs from the frame shown before, so one warm frame at least.
    if (!sized || bench.warm_frames < 1 || bench.frames < bench.warm_frames + 2) {
        throw std::invalid_argument("The benchmark needs a size and a frame to measure");
    }
    Hall hall_scene(bench, host);
    const MoTechTinyScene scene = hall_scene.callbacks();
    MoTechTinyRun run{};
    run.frames = bench.frames;
    run.warm = uint32_t(bench.warm_frames);
    run.width = uint32_t(bench.output.w);
    run.height = uint32_t(bench.output.h);
    run.cpu_budget_ms = bench.cpu_budget_ms;
    const MoTechTinySink sink = hall_scene.sink();
    MoTechTinyResult result{};
    if (!motech_tiny_run(&run, &host, &scene, &sink, &result)) {
        hall_scene.rethrow();
        throw std::runtime_error("The Tiny harness refused the run");
    }
    // The hash of this scene starts at 0, and that of the harness does not.
    result.pictures = hall_scene.pictures();
    return result;
}
} // namespace df
