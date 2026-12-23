// SPDX-License-Identifier: GPL-3.0-or-later
// The soft GPU device against analytic pixels: flat and textured draws, the blend row of standard
// alpha, the alpha test, depth order, fog, the region wrap, a resize that keeps content, the
// readback round trip through the queue and the show placement.
#include "dfs_check.h"
#include "sys/sys_gpu.h"
#include "sys/sys_gpu_soft.h"
#include <atomic>
#include <cmath>
#include <future>
#include <thread>

using namespace dfs::sys;

namespace {
/** A color in the units of the vertices, where 128 is one. */
struct Rgba {
    float r, g, b, a;
};
/** The opaque black every cleared target starts as. */
constexpr uint32_t kBlack = 0xff000000u;
/** The size of the targets most cases use. */
constexpr Size kSmall{8, 8};
/** How far an interpolated depth may sit from the value every corner carries. */
constexpr float kDepthSlack = 1e-4f;

/** Builds a vertex at x y z with a color and texture coordinates. */
GpuVertex vertex(float x, float y, float z, Rgba c, float s = 0, float t = 0, float fog = 0) {
    return {x, y, z, 1.0f, s, t, 1.0f, c.r, c.g, c.b, c.a, fog};
}

/** Appends two triangles that cover a rectangle and returns the first vertex index. */
uint32_t add_quad(GpuCommandList &list, Rect r, float z, Rgba c, float u1 = 1, float v1 = 1,
                  float fog = 0) {
    const auto first = uint32_t(list.vertices.size());
    const float x0 = float(r.x), y0 = float(r.y), x1 = float(r.x + r.w), y1 = float(r.y + r.h);
    const GpuVertex a = vertex(x0, y0, z, c, 0, 0, fog), b = vertex(x1, y0, z, c, u1, 0, fog),
                    d = vertex(x1, y1, z, c, u1, v1, fog), e = vertex(x0, y1, z, c, 0, v1, fog);
    list.vertices.insert(list.vertices.end(), {a, b, d, a, d, e});
    return first;
}

/** Makes a command that creates a target. */
GpuCommand create_target(GpuTarget name, Size size, bool depth = false) {
    GpuCommand c;
    c.kind = GpuCommand::Kind::CreateTarget;
    c.target = name;
    c.size = size;
    c.with_depth = depth;
    return c;
}

/** Makes a command that creates a texture and one that fills level zero. */
GpuCommand create_texture(GpuTexture name, Size size) {
    GpuCommand c;
    c.kind = GpuCommand::Kind::CreateTexture;
    c.texture = name;
    c.size = size;
    return c;
}
GpuCommand upload_texture(GpuTexture name, Size size, std::vector<uint32_t> texels) {
    GpuCommand c;
    c.kind = GpuCommand::Kind::UploadTexture;
    c.texture = name;
    c.rect = {0, 0, size.w, size.h};
    c.texels = std::move(texels);
    return c;
}

/** Makes a pass command over a color target and an optional depth target. */
GpuCommand pass(GpuTarget color, GpuTarget depth, std::optional<uint32_t> clear,
                std::vector<GpuDraw> draws) {
    GpuCommand c;
    c.kind = GpuCommand::Kind::Pass;
    c.pass.color = color;
    c.pass.depth = depth;
    c.pass.clear_color = clear;
    c.pass.draws = std::move(draws);
    return c;
}

/** Reads one pixel of a target. */
uint32_t pixel(const SoftGpuDevice &dev, GpuTarget t, int x, int y) {
    return dev.target_pixels(t)[size_t(y) * size_t(dev.target_size(t).w) + size_t(x)];
}

/** Tells whether a call fails fast with an exception. */
template <class F> bool fails(F &&call) {
    try {
        call();
    } catch (const std::exception &) {
        return true;
    }
    return false;
}

/** One flat quad covers exactly the pixels whose centers it holds. */
void flat_quad() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    const uint32_t first = add_quad(l, {2, 2, 4, 4}, 0, {1, 0.5f, 0, 1});
    l.commands.push_back(pass(1, kNoGpuName, kBlack, {{GpuPipeline{}, first, 6}}));
    dev.replay(l);
    CHECK(pixel(dev, 1, 3, 3) == 0xff004080u);
    CHECK(pixel(dev, 1, 2, 2) == 0xff004080u);
    CHECK(pixel(dev, 1, 5, 5) == 0xff004080u);
    CHECK(pixel(dev, 1, 1, 2) == kBlack && pixel(dev, 1, 6, 6) == kBlack);
    CHECK(pixel(dev, 1, 2, 6) == kBlack && pixel(dev, 1, 6, 2) == kBlack);
}

/** A textured triangle pair samples the texel under each pixel and the color modulates it. */
void textured_modulate() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    l.commands.push_back(create_texture(7, {2, 2}));
    l.commands.push_back(
        upload_texture(7, {2, 2}, {0xff0000ffu, 0xff00ff00u, 0xffff0000u, 0xffffffffu}));
    GpuPipeline p;
    p.textured = true;
    p.sampler.texture = 7;
    const uint32_t full = add_quad(l, {0, 0, 4, 4}, 0, {1, 1, 1, 1});
    const uint32_t dim = add_quad(l, {4, 4, 4, 4}, 0, {0.25f, 0.25f, 0.25f, 1});
    l.commands.push_back(pass(1, kNoGpuName, kBlack, {{p, full, 6}, {p, dim, 6}}));
    dev.replay(l);
    CHECK(pixel(dev, 1, 0, 0) == 0xff0000ffu && pixel(dev, 1, 3, 0) == 0xff00ff00u);
    CHECK(pixel(dev, 1, 0, 3) == 0xffff0000u && pixel(dev, 1, 3, 3) == 0xffffffffu);
    // A quarter color keeps a quarter of the white texel: 0.25 of one is 64 of 255.
    CHECK(pixel(dev, 1, 7, 7) == 0xff404040u);
}

/** Standard alpha blends the source over the destination with the source alpha. */
void alpha_blend_row() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    GpuPipeline p;
    p.blend.enabled = true;
    p.blend.source = GpuBlendFactor::SourceAlpha;
    p.blend.destination = GpuBlendFactor::OneMinusSourceAlpha;
    const uint32_t first = add_quad(l, {0, 0, 8, 8}, 0, {1, 0, 0, 0.25f});
    l.commands.push_back(pass(1, kNoGpuName, 0xffffffffu, {{p, first, 6}}));
    dev.replay(l);
    // 0.25 of red 128 over white: red 223, green and blue 191.
    CHECK((pixel(dev, 1, 4, 4) & 0xffffffu) == 0xbfbfdfu);
    GpuCommandList sub;
    p.blend.equation = GpuBlendEquation::ReverseSubtract;
    p.blend.source = p.blend.destination = GpuBlendFactor::One;
    const uint32_t again = add_quad(sub, {0, 0, 8, 8}, 0, {1, 1, 1, 1});
    sub.commands.push_back(pass(1, kNoGpuName, std::nullopt, {{p, again, 6}}));
    dev.replay(sub);
    // Destination minus source: 223 less 128 and 191 less 128.
    CHECK((pixel(dev, 1, 4, 4) & 0xffffffu) == 0x3f3f5fu);
}

/** A fragment that fails the alpha test is discarded. */
void alpha_test_discard() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    GpuPipeline p;
    p.alpha_test = {true, GpuCompare::GreaterEqual, 0.5f};
    const uint32_t weak = add_quad(l, {0, 0, 4, 8}, 0, {1, 1, 1, 0.25f});
    const uint32_t solid = add_quad(l, {4, 0, 4, 8}, 0, {1, 1, 1, 1});
    l.commands.push_back(pass(1, kNoGpuName, kBlack, {{p, weak, 6}, {p, solid, 6}}));
    dev.replay(l);
    CHECK(pixel(dev, 1, 1, 1) == kBlack);
    CHECK(pixel(dev, 1, 6, 1) == 0xff808080u);
}

/** Depth with GreaterEqual keeps the nearer pixel whatever the draw order. */
void depth_order() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall, true));
    GpuPipeline p;
    p.depth = {true, GpuCompare::GreaterEqual, true};
    const uint32_t near_red = add_quad(l, {0, 0, 8, 8}, 0.8f, {1, 0, 0, 1});
    const uint32_t far_green = add_quad(l, {0, 0, 8, 8}, 0.5f, {0, 1, 0, 1});
    const uint32_t nearest_blue = add_quad(l, {4, 0, 4, 8}, 0.9f, {0, 0, 1, 1});
    GpuCommand c = pass(1, 1, kBlack, {{p, near_red, 6}, {p, far_green, 6}, {p, nearest_blue, 6}});
    c.pass.clear_depth = 0.0f;
    l.commands.push_back(std::move(c));
    dev.replay(l);
    CHECK(pixel(dev, 1, 1, 1) == 0xff000080u);
    CHECK(pixel(dev, 1, 6, 1) == 0xff800000u);
    CHECK(std::fabs(dev.target_depth(1)[size_t(1) * 8 + 6] - 0.9f) < kDepthSlack);
    CHECK(std::fabs(dev.target_depth(1)[size_t(1) * 8 + 1] - 0.8f) < kDepthSlack);
    GpuCommandList bad;
    bad.vertices = l.vertices;
    bad.commands.push_back(pass(1, kNoGpuName, std::nullopt, {{p, near_red, 6}}));
    CHECK(fails([&] { dev.replay(bad); }));
}

/** Fog mixes toward its color as the vertex fog falls to zero. */
void fog_mix() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    GpuPipeline p;
    p.fog = true;
    p.fog_color[0] = p.fog_color[1] = p.fog_color[2] = 1.0f;
    const uint32_t thick = add_quad(l, {0, 0, 4, 8}, 0, {1, 0, 0, 1}, 1, 1, 0.0f);
    const uint32_t clear = add_quad(l, {4, 0, 4, 8}, 0, {1, 0, 0, 1}, 1, 1, 255.0f);
    l.commands.push_back(pass(1, kNoGpuName, kBlack, {{p, thick, 6}, {p, clear, 6}}));
    dev.replay(l);
    CHECK(pixel(dev, 1, 1, 1) == 0xffffffffu);
    CHECK(pixel(dev, 1, 6, 1) == 0xff000080u);
}

/** The region clamp holds the texel index between its limits, and repeat tiles the texture. */
void wrap_region() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, {8, 2}));
    l.commands.push_back(create_texture(3, {4, 1}));
    l.commands.push_back(
        upload_texture(3, {4, 1}, {0xff000010u, 0xff000020u, 0xff000030u, 0xff000040u}));
    GpuPipeline clamp;
    clamp.textured = true;
    clamp.sampler.texture = 3;
    clamp.sampler.wrap_u = clamp.sampler.wrap_v = GpuWrap::RegionClamp;
    clamp.sampler.min_u = 1;
    clamp.sampler.max_u = 2;
    GpuPipeline repeat = clamp;
    repeat.sampler.wrap_u = repeat.sampler.wrap_v = GpuWrap::Repeat;
    const uint32_t held = add_quad(l, {0, 0, 4, 1}, 0, {1, 1, 1, 1});
    const uint32_t tiled = add_quad(l, {0, 1, 8, 1}, 0, {1, 1, 1, 1}, 2, 1);
    l.commands.push_back(pass(1, kNoGpuName, kBlack, {{clamp, held, 6}, {repeat, tiled, 6}}));
    dev.replay(l);
    // Texel 0 reads 1 and texel 3 reads 2 under the region.
    CHECK(pixel(dev, 1, 0, 0) == 0xff000020u && pixel(dev, 1, 1, 0) == 0xff000020u);
    CHECK(pixel(dev, 1, 2, 0) == 0xff000030u && pixel(dev, 1, 3, 0) == 0xff000030u);
    // Two repeats over eight pixels: pixel 5 is texel 1, and pixel 7 is texel 3.
    CHECK(pixel(dev, 1, 5, 1) == 0xff000020u && pixel(dev, 1, 7, 1) == 0xff000040u);
}

/** A resize keeps the overlap and zeroes what is new. */
void resize_keeps_content() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, {4, 4}));
    const uint32_t first = add_quad(l, {0, 0, 4, 4}, 0, {1, 1, 1, 1});
    l.commands.push_back(pass(1, kNoGpuName, 0xff112233u, {{GpuPipeline{}, first, 6}}));
    GpuCommand resize;
    resize.kind = GpuCommand::Kind::ResizeTarget;
    resize.target = 1;
    resize.size = {6, 3};
    l.commands.push_back(resize);
    dev.replay(l);
    CHECK(dev.target_size(1).w == 6 && dev.target_size(1).h == 3);
    CHECK(pixel(dev, 1, 3, 2) == 0xff808080u);
    CHECK(pixel(dev, 1, 5, 0) == 0u && pixel(dev, 1, 4, 2) == 0u);
}

/** Guest pixels uploaded into a target come back whole from a readback. */
void readback_round_trip() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, {4, 4}));
    GpuCommand up;
    up.kind = GpuCommand::Kind::UploadTarget;
    up.target = 1;
    up.rect = {1, 1, 2, 2};
    up.texels = {1, 2, 3, 4};
    l.commands.push_back(up);
    dev.replay(l);
    // The same call through the queue, from another thread, served by this one.
    auto result = std::async(std::launch::async, [] { return gpu_readback(1, {0, 0, 4, 4}); });
    while (result.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        (void)gpu_service(dev);
        std::this_thread::yield();
    }
    const auto pixels = result.get();
    CHECK(pixels.size() == 16);
    CHECK(pixels[1 * 4 + 1] == 1u && pixels[1 * 4 + 2] == 2u && pixels[2 * 4 + 1] == 3u &&
          pixels[2 * 4 + 2] == 4u && pixels[0] == 0u && pixels[3 * 4 + 3] == 0u);
    // One texel stretches over the whole rectangle by nearest sampling.
    GpuCommandList stretch;
    GpuCommand fill = up;
    fill.rect = {0, 0, 4, 4};
    fill.size = {1, 1};
    fill.texels = {9};
    stretch.commands.push_back(fill);
    dev.replay(stretch);
    CHECK(pixel(dev, 1, 0, 0) == 9u && pixel(dev, 1, 3, 3) == 9u);
}

/** A target copy gives a draw a texture view of the target region. */
void target_copy_to_texture() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    l.commands.push_back(create_texture(5, {4, 4}));
    const uint32_t first = add_quad(l, {2, 2, 4, 4}, 0, {1, 0, 0, 1});
    l.commands.push_back(pass(1, kNoGpuName, kBlack, {{GpuPipeline{}, first, 6}}));
    GpuCommand copy;
    copy.kind = GpuCommand::Kind::CopyTargetToTexture;
    copy.target = 1;
    copy.texture = 5;
    copy.rect = {2, 2, 4, 4};
    l.commands.push_back(copy);
    GpuPipeline p;
    p.textured = true;
    p.sampler.texture = 5;
    const uint32_t view = add_quad(l, {0, 0, 2, 2}, 0, {1, 1, 1, 1});
    l.commands.push_back(pass(1, kNoGpuName, std::nullopt, {{p, view, 6}}));
    dev.replay(l);
    CHECK(pixel(dev, 1, 0, 0) == 0xff000080u && pixel(dev, 1, 1, 1) == 0xff000080u);
}

/** Show places the source rectangle in dest and leaves black borders. */
void show_placement() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, {4, 4}));
    const uint32_t left = add_quad(l, {0, 0, 2, 4}, 0, {1, 0, 0, 1});
    const uint32_t right = add_quad(l, {2, 0, 2, 4}, 0, {0, 0, 1, 1});
    l.commands.push_back(
        pass(1, kNoGpuName, kBlack, {{GpuPipeline{}, left, 6}, {GpuPipeline{}, right, 6}}));
    dev.replay(l);
    dev.set_output({8, 8});
    GpuDisplay display;
    display.target = 1;
    display.source = {0, 0, 4, 4};
    dev.show(display, {0, 2, 8, 4}, Presentation{}, nullptr);
    const auto &canvas = dev.canvas();
    CHECK(canvas[0] == kBlack && canvas[size_t(7) * 8 + 7] == kBlack);
    CHECK(canvas[size_t(2) * 8 + 1] == 0xff000080u && canvas[size_t(5) * 8 + 6] == 0xff800000u);
    Presentation dark;
    dark.brightness = 0;
    dev.show(display, {0, 0, 8, 8}, dark, nullptr);
    CHECK(canvas[size_t(3) * 8 + 3] == kBlack && dev.shows() == 2);
    display.source = {2, 0, 2, 4};
    dev.show(display, {0, 0, 8, 8}, Presentation{}, nullptr);
    CHECK(canvas[0] == 0xff800000u && canvas[size_t(7) * 8 + 7] == 0xff800000u);
}

/** Bad names, duplicate names and bad sizes fail fast. */
void fail_fast() {
    SoftGpuDevice dev;
    GpuCommandList l;
    l.commands.push_back(create_target(1, kSmall));
    dev.replay(l);
    GpuCommandList again;
    again.commands.push_back(create_target(1, kSmall));
    CHECK(fails([&] { dev.replay(again); }));
    GpuCommandList unknown;
    unknown.commands.push_back(pass(9, kNoGpuName, kBlack, {}));
    CHECK(fails([&] { dev.replay(unknown); }));
    GpuCommandList empty;
    empty.commands.push_back(create_target(2, {0, 4}));
    CHECK(fails([&] { dev.replay(empty); }));
    GpuCommand up;
    up.kind = GpuCommand::Kind::UploadTarget;
    up.target = 1;
    up.rect = {0, 0, 2, 2};
    up.texels = {1};
    GpuCommandList short_texels;
    short_texels.commands.push_back(up);
    CHECK(fails([&] { dev.replay(short_texels); }));
    CHECK(fails([&] { (void)dev.target_size(5); }));
}

/** Lists replay in the order they were queued, and the hooks run. */
void queue_order_and_hooks() {
    static std::atomic<int> woke{0}, waited{0};
    set_gpu_enqueue_hook([] { ++woke; });
    set_gpu_wait_hook([] { ++waited; });
    SoftGpuDevice dev;
    for (GpuTarget name : {GpuTarget{3}, GpuTarget{4}}) {
        GpuCommandList l;
        l.commands.push_back(create_target(name, {2, 2}));
        gpu_enqueue(std::move(l));
    }
    CHECK(gpu_pending() == 2 && woke == 2);
    CHECK(gpu_service(dev) == 2 && gpu_pending() == 0);
    CHECK(dev.target_size(3).w == 2 && dev.target_size(4).h == 2);
    gpu_run_wait_hook();
    CHECK(waited == 1);
    set_gpu_enqueue_hook(nullptr);
    set_gpu_wait_hook(nullptr);
    gpu_run_wait_hook();
    CHECK(waited == 1);
}
} // namespace

/** Runs every case. */
/** A device that records the lists it replays in order and notes any two replays that overlap. */
class OrderDevice final : public GpuDevice {
  public:
    std::vector<uint32_t> seen;
    std::atomic<int> inside{0};
    std::atomic<bool> overlapped{false};
    void replay(GpuCommandList &list) override {
        if (inside.fetch_add(1) != 0) {
            overlapped = true;
        }
        std::this_thread::yield();
        seen.push_back(list.commands[0].texture);
        inside.fetch_sub(1);
    }
    void show(const GpuDisplay &, Rect, Presentation, const OverlayFrame *) override {}
    int max_size() const override {
        return 1;
    }
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
};

/** The presenter and the wait hook of a producer both serve the queue. Served at once, the lists
 *  still replay one servicer at a time and in the order they were queued. */
void concurrent_servicers_keep_order() {
    constexpr uint32_t kLists = 400;
    OrderDevice device;
    std::atomic<bool> done{false};
    std::vector<std::thread> servicers;
    for (int i = 0; i < 3; ++i) {
        servicers.emplace_back([&] {
            while (!done) {
                (void)gpu_service(device);
            }
        });
    }
    for (uint32_t i = 0; i < kLists; ++i) {
        GpuCommandList list;
        GpuCommand c;
        c.kind = GpuCommand::Kind::DestroyTexture;
        c.texture = i;
        list.commands.push_back(c);
        gpu_enqueue(std::move(list));
    }
    while (gpu_pending() != 0) {
        std::this_thread::yield();
    }
    done = true;
    for (auto &t : servicers) {
        t.join();
    }
    CHECK(!device.overlapped && device.seen.size() == kLists);
    for (uint32_t i = 0; i < device.seen.size(); ++i) {
        CHECK(device.seen[i] == i);
    }
}

int main() {
    test_begin();
    concurrent_servicers_keep_order();
    flat_quad();
    textured_modulate();
    alpha_blend_row();
    alpha_test_discard();
    depth_order();
    fog_mix();
    wrap_region();
    resize_keeps_content();
    readback_round_trip();
    target_copy_to_texture();
    show_placement();
    fail_fast();
    queue_order_and_hooks();
    return test_finish();
}
