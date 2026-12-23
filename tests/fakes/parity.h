// SPDX-License-Identifier: GPL-3.0-or-later
// The visual parity bar, the shared analytic scenes and the report readers of the GPU tests.
#pragma once
#include "sys/sys_gpu.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace dfs::test {
/** The largest per channel error, in bytes, a pixel may have and still count as equal. */
inline constexpr int kParityChannelBar = 8;
/** The share of pixels that may lie past the channel bar. */
inline constexpr double kParityFractionBar = 0.005;
/** Bits in one channel of a packed pixel and the largest value of one. */
inline constexpr int kChannelBits = 8;
inline constexpr int kChannelMaxValue = 255;
inline constexpr int kPixelBits = 32;

/** What comparing two images found. */
struct Parity {
    int max_error = 0;        /**< The largest error of any channel of any pixel. */
    double fraction_past = 0; /**< The share of pixels with a channel error past the bar. */
    bool same_size = true;
};

/** Gives the largest channel difference of two 0xAABBGGRR pixels. */
inline int channel_error(uint32_t a, uint32_t b) {
    int worst = 0;
    for (int shift = 0; shift < kPixelBits; shift += kChannelBits) {
        const int x = int((a >> shift) & kChannelMaxValue),
                  y = int((b >> shift) & kChannelMaxValue);
        worst = std::max(worst, std::abs(x - y));
    }
    return worst;
}

/** Measures two 0xAABBGGRR images of one size: the largest channel error and the fraction of
 *  pixels with an error past the bar. Images of different sizes are a total mismatch. */
inline Parity parity(std::span<const uint32_t> a, std::span<const uint32_t> b) {
    Parity result;
    if (a.size() != b.size()) {
        return {kChannelMaxValue, 1.0, false};
    }
    size_t past = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const int error = channel_error(a[i], b[i]);
        result.max_error = std::max(result.max_error, error);
        past += error > kParityChannelBar ? 1 : 0;
    }
    result.fraction_past = a.empty() ? 0.0 : double(past) / double(a.size());
    return result;
}

/** Says whether a measurement meets the bar of the visual parity. */
inline bool within_bar(const Parity &p) {
    return p.same_size && p.fraction_past <= kParityFractionBar;
}

/** The side of every scene target in pixels. */
inline constexpr int kSceneSide = 16;
/** The names every scene gives its one target and its one texture. */
inline constexpr sys::GpuTarget kSceneTarget = 1;
inline constexpr sys::GpuTexture kSceneTexture = 1;
/** The side of the scene texture in texels. */
inline constexpr int kSceneTexels = 2;
/** The guest byte that stands for a color value of one. */
inline constexpr float kGuestOneByte = 128.0f;
/** The opaque black every scene clears to. */
inline constexpr uint32_t kSceneBlack = 0xFF000000u;
/** The four texels of the scene texture: red, green, blue, white. */
inline constexpr uint32_t kSceneTexel[kSceneTexels * kSceneTexels] = {0xFF0000FFu, 0xFF00FF00u,
                                                                      0xFFFF0000u, 0xFFFFFFFFu};

/** A vertex color in guest units, one meaning the guest byte 128. */
struct Tint {
    float r, g, b, a;
};
/** A rectangle in target pixels by its corners. */
struct Corners {
    float x0, y0, x1, y1;
};
/** The texture coordinates of a rectangle's corners. */
struct Coords {
    float s0 = 0, t0 = 0, s1 = 1, t1 = 1;
};

/** One scene: the commands that draw it and the pixels it must leave in the target. */
struct ParityScene {
    const char *name;
    sys::Size size;
    sys::GpuCommandList list;
    std::vector<uint32_t> expected;
};

/** Packs three bytes into an opaque 0xAABBGGRR pixel. */
inline uint32_t opaque(int r, int g, int b) {
    return 0xFF000000u | (uint32_t(b) << (2 * kChannelBits)) | (uint32_t(g) << kChannelBits) |
           uint32_t(r);
}

/** The byte a color value of v leaves in a target when nothing modulates it. */
inline int stored(float v) {
    return int(std::lround(std::clamp(v * kGuestOneByte, 0.0f, float(kChannelMaxValue))));
}

/** The pipeline every scene starts from: the whole target as scissor and the alpha channel kept,
 *  so the opaque clear decides the alpha of every result. */
inline sys::GpuPipeline scene_pipeline() {
    sys::GpuPipeline pipeline;
    pipeline.scissor = {0, 0, kSceneSide, kSceneSide};
    pipeline.mask.a = false;
    return pipeline;
}

/** Appends one quad of two triangles to the vertices and to the draws of the last pass. */
inline void draw_quad(sys::GpuCommandList &list, const sys::GpuPipeline &pipeline, Corners c,
                      Tint tint, float z, Coords uv = {}, float fog = 255.0f) {
    const auto first = uint32_t(list.vertices.size());
    const auto vertex = [&](float x, float y, float s, float t) {
        return sys::GpuVertex{x, y, z, 1.0f, s, t, 1.0f, tint.r, tint.g, tint.b, tint.a, fog};
    };
    const sys::GpuVertex a = vertex(c.x0, c.y0, uv.s0, uv.t0), b = vertex(c.x1, c.y0, uv.s1, uv.t0);
    const sys::GpuVertex d = vertex(c.x0, c.y1, uv.s0, uv.t1), e = vertex(c.x1, c.y1, uv.s1, uv.t1);
    for (const sys::GpuVertex &v : {a, b, d, b, e, d}) {
        list.vertices.push_back(v);
    }
    list.commands.back().pass.draws.push_back({pipeline, first, 6});
}

/** Starts a scene: creates the target and the texture, uploads the four texels and opens the
 *  pass that the draws append to. */
inline ParityScene begin_scene(const char *name, uint32_t clear) {
    ParityScene scene{name, {kSceneSide, kSceneSide}, {}, {}};
    scene.expected.assign(size_t(kSceneSide) * size_t(kSceneSide), clear);
    sys::GpuCommand target;
    target.kind = sys::GpuCommand::Kind::CreateTarget;
    target.target = kSceneTarget;
    target.size = scene.size;
    target.with_depth = true;
    sys::GpuCommand texture;
    texture.kind = sys::GpuCommand::Kind::CreateTexture;
    texture.texture = kSceneTexture;
    texture.size = {kSceneTexels, kSceneTexels};
    sys::GpuCommand upload;
    upload.kind = sys::GpuCommand::Kind::UploadTexture;
    upload.texture = kSceneTexture;
    upload.rect = {0, 0, kSceneTexels, kSceneTexels};
    upload.texels.assign(std::begin(kSceneTexel), std::end(kSceneTexel));
    sys::GpuCommand pass;
    pass.kind = sys::GpuCommand::Kind::Pass;
    pass.pass.color = kSceneTarget;
    pass.pass.depth = kSceneTarget;
    pass.pass.clear_color = clear;
    pass.pass.clear_depth = 0.0f;
    scene.list.commands = {target, texture, upload, pass};
    return scene;
}

/** Writes pixel into every expected pixel of the rectangle from x0 y0 up to x1 y1. */
inline void fill_expected(ParityScene &scene, int x0, int y0, int x1, int y1, uint32_t pixel) {
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            scene.expected[size_t(y) * size_t(kSceneSide) + size_t(x)] = pixel;
        }
    }
}

/** A flat quad: the vertex color is what the target holds. */
inline ParityScene scene_flat() {
    ParityScene scene = begin_scene("flat quad", kSceneBlack);
    draw_quad(scene.list, scene_pipeline(), {4, 4, 12, 12}, {1.0f, 0.5f, 0.25f, 1.0f}, 0.5f);
    fill_expected(scene, 4, 4, 12, 12, opaque(stored(1.0f), stored(0.5f), stored(0.25f)));
    return scene;
}

/** A textured triangle pair under Modulate: each texel is scaled by the vertex color. */
inline ParityScene scene_modulate() {
    ParityScene scene = begin_scene("modulated texture", kSceneBlack);
    sys::GpuPipeline pipeline = scene_pipeline();
    pipeline.textured = true;
    pipeline.sampler.texture = kSceneTexture;
    constexpr float kHalfTint = 0.5f;
    draw_quad(scene.list, pipeline, {4, 4, 12, 12}, {kHalfTint, kHalfTint, kHalfTint, 1.0f}, 0.5f);
    for (int quadrant = 0; quadrant < kSceneTexels * kSceneTexels; ++quadrant) {
        const uint32_t texel = kSceneTexel[quadrant];
        const auto scaled = [&](int shift) {
            return int(std::lround(float((texel >> shift) & kChannelMaxValue) * kHalfTint));
        };
        const int x = 4 + (quadrant % kSceneTexels) * 4, y = 4 + (quadrant / kSceneTexels) * 4;
        fill_expected(scene, x, y, x + 4, y + 4,
                      opaque(scaled(0), scaled(kChannelBits), scaled(2 * kChannelBits)));
    }
    return scene;
}

/** The standard alpha blend of the GS: source over destination by the source alpha. */
inline ParityScene scene_blend() {
    ParityScene scene = begin_scene("alpha blend", opaque(200, 100, 50));
    sys::GpuPipeline pipeline = scene_pipeline();
    pipeline.blend = {true,
                      sys::GpuBlendEquation::Add,
                      sys::GpuBlendFactor::SourceAlpha,
                      sys::GpuBlendFactor::OneMinusSourceAlpha,
                      0,
                      1};
    constexpr float kAlpha = 0.5f;
    draw_quad(scene.list, pipeline, {4, 4, 12, 12}, {1.5f, 0.0f, 1.0f, kAlpha}, 0.5f);
    const auto mixed = [&](float value, int under) {
        return int(std::lround(float(stored(value)) * kAlpha + float(under) * (1.0f - kAlpha)));
    };
    fill_expected(scene, 4, 4, 12, 12, opaque(mixed(1.5f, 200), mixed(0.0f, 100), mixed(1.0f, 50)));
    return scene;
}

/** The alpha test: a fragment under the reference leaves the pixel as it was. */
inline ParityScene scene_alpha_test() {
    ParityScene scene = begin_scene("alpha test", kSceneBlack);
    sys::GpuPipeline pipeline = scene_pipeline();
    pipeline.alpha_test = {true, sys::GpuCompare::GreaterEqual, 0.5f};
    draw_quad(scene.list, pipeline, {2, 4, 8, 12}, {1.0f, 1.0f, 1.0f, 0.25f}, 0.5f);
    draw_quad(scene.list, pipeline, {8, 4, 14, 12}, {1.0f, 1.0f, 1.0f, 1.0f}, 0.5f);
    fill_expected(scene, 8, 4, 14, 12, opaque(stored(1.0f), stored(1.0f), stored(1.0f)));
    return scene;
}

/** Depth as the GS keeps it: a nearer pixel has the larger value and wins in either draw order. */
inline ParityScene scene_depth() {
    ParityScene scene = begin_scene("depth order", kSceneBlack);
    sys::GpuPipeline pipeline = scene_pipeline();
    pipeline.depth = {true, sys::GpuCompare::GreaterEqual, true};
    constexpr float kNear = 0.8f, kFar = 0.4f;
    const Tint red{1.0f, 0.0f, 0.0f, 1.0f}, green{0.0f, 1.0f, 0.0f, 1.0f};
    draw_quad(scene.list, pipeline, {2, 2, 10, 6}, red, kNear);
    draw_quad(scene.list, pipeline, {6, 2, 14, 6}, green, kFar);
    draw_quad(scene.list, pipeline, {6, 8, 14, 12}, green, kFar);
    draw_quad(scene.list, pipeline, {2, 8, 10, 12}, red, kNear);
    for (const int top : {2, 8}) {
        fill_expected(scene, 2, top, 10, top + 4, opaque(stored(1.0f), 0, 0));
        fill_expected(scene, 10, top, 14, top + 4, opaque(0, stored(1.0f), 0));
    }
    return scene;
}

/** Fog: a vertex fog value of zero shows the fog color alone, 255 shows the fragment. */
inline ParityScene scene_fog() {
    ParityScene scene = begin_scene("fog", kSceneBlack);
    sys::GpuPipeline pipeline = scene_pipeline();
    pipeline.fog = true;
    pipeline.fog_color[1] = 0.5f;
    pipeline.fog_color[2] = 1.0f;
    draw_quad(scene.list, pipeline, {2, 2, 8, 14}, {1.0f, 1.0f, 1.0f, 1.0f}, 0.5f, {}, 0.0f);
    draw_quad(scene.list, pipeline, {8, 2, 14, 14}, {1.0f, 1.0f, 1.0f, 1.0f}, 0.5f, {}, 255.0f);
    fill_expected(scene, 2, 2, 8, 14, opaque(0, int(std::lround(0.5f * kChannelMaxValue)), 255));
    fill_expected(scene, 8, 2, 14, 14, opaque(stored(1.0f), stored(1.0f), stored(1.0f)));
    return scene;
}

/** The repeat wrap: texture coordinates from zero to two show the texture twice per axis. */
inline ParityScene scene_wrap() {
    ParityScene scene = begin_scene("wrap repeat", kSceneBlack);
    sys::GpuPipeline pipeline = scene_pipeline();
    pipeline.textured = true;
    pipeline.sampler.texture = kSceneTexture;
    draw_quad(scene.list, pipeline, {4, 4, 12, 12}, {1.0f, 1.0f, 1.0f, 1.0f}, 0.5f,
              {0.0f, 0.0f, 2.0f, 2.0f});
    for (int y = 4; y < 12; ++y) {
        for (int x = 4; x < 12; ++x) {
            const uint32_t texel = kSceneTexel[((y - 4) / 2 % kSceneTexels) * kSceneTexels +
                                               (x - 4) / 2 % kSceneTexels];
            fill_expected(scene, x, y, x + 1, y + 1, texel);
        }
    }
    return scene;
}

/** Every scene, each on its own target and texture so one device can run them in turn. */
inline std::vector<ParityScene> parity_scenes() {
    std::vector<ParityScene> all;
    all.push_back(scene_flat());
    all.push_back(scene_modulate());
    all.push_back(scene_blend());
    all.push_back(scene_alpha_test());
    all.push_back(scene_depth());
    all.push_back(scene_fog());
    all.push_back(scene_wrap());
    return all;
}

/** Replays a scene on a device and reads its target back through a readback command. A scene
 *  runs once per device, since it creates its target. */
inline std::vector<uint32_t> run_scene(sys::GpuDevice &device, ParityScene scene) {
    auto readback = std::make_shared<sys::GpuReadback>();
    const sys::Rect all{0, 0, scene.size.w, scene.size.h};
    readback->rect = all;
    sys::GpuCommand read;
    read.kind = sys::GpuCommand::Kind::Readback;
    read.target = kSceneTarget;
    read.rect = all;
    read.readback = readback;
    scene.list.commands.push_back(read);
    device.replay(scene.list);
    std::lock_guard lock(readback->lock);
    return readback->pixels;
}

/** What a report said about the GPU time. */
enum class GpuReading { Missing, Unavailable, Value };
/** The p99 of the GPU time a telemetry line holds, when it holds one. */
struct GpuP99 {
    GpuReading reading = GpuReading::Missing;
    double ms = 0;
};

/** Reads the GPU time of one telemetry line: the p99 in milliseconds, the word unavailable when
 *  the device has no timer, or missing when the line has no GPU part. */
inline GpuP99 parse_gpu_p99(const char *line) {
    constexpr std::string_view kTag = "gpu_ms";
    constexpr std::string_view kNone = "unavailable";
    constexpr std::string_view kKey = "p99=";
    const char *tag = std::strstr(line, kTag.data());
    if (!tag) {
        return {};
    }
    tag += kTag.size();
    while (*tag == ' ') {
        ++tag;
    }
    if (!std::strncmp(tag, kNone.data(), kNone.size())) {
        return {GpuReading::Unavailable, 0};
    }
    const char *key = std::strstr(tag, kKey.data());
    return key ? GpuP99{GpuReading::Value, std::strtod(key + kKey.size(), nullptr)} : GpuP99{};
}

/** Reads a named counter out of report text, as name followed by an equals sign, a colon or
 *  spaces and then the number. False when the report never names it. */
inline bool parse_counter(const char *text, const char *name, uint64_t &value) {
    const char *at = std::strstr(text, name);
    if (!at) {
        return false;
    }
    at += std::strlen(name);
    while (*at == '=' || *at == ':' || *at == ' ') {
        ++at;
    }
    if (*at < '0' || *at > '9') {
        return false;
    }
    value = std::strtoull(at, nullptr, 10);
    return true;
}
} // namespace dfs::test
