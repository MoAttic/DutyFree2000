// SPDX-License-Identifier: GPL-3.0-or-later
// The renderer bridge from GS primitives to GPU commands, against recording devices: every row of
// the blend table, the compare tables, target sizes at four scales, display sources at odd sizes,
// the span refusal, the texture cache, target copies, alpha fail passes, clears, aliases, masks,
// and the list per tick under each present rate. No pixel is stored anywhere.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <memory>
#include <new>
#include <utility>
#include <vector>

using namespace dfs;
using namespace dfs::renderer;

namespace {
/** The cap at or under which a run shows one picture per tick, in Hz. */
constexpr int kTickRateHz = 60;
/** Counts the heap allocations of the thread while a count is open. */
thread_local bool g_counting = false;
uint64_t g_allocations = 0, g_allocated_bytes = 0;
} // namespace

/** Every allocation of the test goes through here, so a steady field can be held to none. None of
 *  the three is inlined, or GCC reads a delete as a free of what new returned and refuses it. */
[[gnu::noinline]] void *operator new(std::size_t size) {
    g_allocations += g_counting ? 1u : 0u;
    g_allocated_bytes += g_counting ? size : 0u;
    if (void *at = std::malloc(size > 0 ? size : 1)) {
        return at;
    }
    throw std::bad_alloc();
}
[[gnu::noinline]] void operator delete(void *at) noexcept {
    std::free(at);
}
[[gnu::noinline]] void operator delete(void *at, std::size_t) noexcept {
    std::free(at);
}

namespace {
/** The device every enqueue serves at once, so a test reads what the device thread would see. */
test::FakeGpu g_record;
test::FakeGpu *g_device = nullptr;
void serve() {
    if (g_device) {
        (void)sys::gpu_service(g_device->api());
    }
}

/** The GS blend terms and the C factors by their register values. */
constexpr int kCs = 0, kCd = 1, kZero = 2;
constexpr int kAs = 0, kAd = 1, kFix = 2;
/** The bits of the color mask a case looks at. */
constexpr uint32_t kBlueBit = 4, kAlphaBit = 8, kEveryBit = 15;

/** Says whether the call throws. */
bool throws(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::exception &) {
        return true;
    }
    return false;
}

/** Starts a scene: drops every object and starts the recording over. Not inlined, or GCC sees the
 *  device of a caller's frame kept in g_device and refuses it. The next scene replaces it. */
[[gnu::noinline]] void fresh(test::FakeGpu &device = g_record) {
    g_device = &g_record;
    gs_gpu_set_scale({});
    registry_clear();
    gs_gpu_reset();
    g_record.clear();
    g_device = &device;
}

/** FRAME, ZBUF and SCISSOR of a draw into a buffer w by h pixels with fbw 10 unless told. */
GsTarget make_target(int w = 640, int h = 448, uint32_t fbp = 0, uint32_t fbw = 10) {
    GsTarget t{};
    t.fpsm = 0;
    t.zpsm = 0x30;
    t.fbp = fbp;
    t.fbw = fbw;
    t.zbp = 0x3000;
    t.zmsk = false;
    t.sx1 = w - 1;
    t.sy1 = h - 1;
    return t;
}

/** The state of a draw that blends nothing, tests nothing and keeps the color clamp on. */
GsPixelState plain() {
    GsPixelState s{};
    s.colclamp = true;
    return s;
}

/** A vertex with a color in guest bytes. */
GsVertex vertex(float x, float y, float r = 128, float g = 128, float b = 128, float a = 128) {
    return GsVertex{x, y, 0, r, g, b, a, 0, 0, 1, 0, false};
}

/** A sprite from the corner x0, y0 to x1, y1 in the buffer. */
GsDraw sprite(const GsTarget &t, float x0, float y0, float x1, float y1, const GsPixelState &s,
              float r = 128, float g = 128, float b = 128, float a = 128) {
    GsDraw d{};
    d.kind = GsPrimitive::Sprite;
    d.vertex_count = 2;
    d.vertices[0] = vertex(x0, y0, r, g, b, a);
    d.vertices[1] = vertex(x1, y1, r, g, b, a);
    d.target = t;
    d.state = s;
    return d;
}

/** A texture of one level, sampled with the texel coordinates of a sprite. */
GsTexture texture_of(TextureHandle handle, int w, int h) {
    GsTexture t{};
    t.enabled = true;
    t.wms = t.wmt = 1;
    t.tcc = true;
    t.tbp = 0x5000;
    t.tbw = 1;
    t.width = w;
    t.height = h;
    for (auto &level : t.levels) {
        level = kNoTexture;
    }
    t.levels[0] = handle;
    return t;
}

/** Marks the end of a field for the buffer so the recorded list reaches the device. */
sys::GpuDisplay show_field(const GsTarget &t, int w, int h) {
    sys::GpuDisplay out;
    const GsDisplay display{t.fbp, t.fbw, 0, 0, 0, w, h, false, 0};
    CHECK(gs_gpu_present(display, out));
    return out;
}

/** Where a blend factor symbol lands for a C term. */
MoTechGpuBlendFactor factor(char symbol, int c) {
    const bool inverse = symbol == 'N';
    if (symbol == 'Z') {
        return MOTECH_GPU_FACTOR_ZERO;
    }
    if (symbol == '1') {
        return MOTECH_GPU_FACTOR_ONE;
    }
    if (c == kAs) {
        return inverse ? MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA : MOTECH_GPU_FACTOR_SOURCE_ALPHA;
    }
    if (c == kAd) {
        return inverse ? MOTECH_GPU_FACTOR_ONE_MINUS_DESTINATION_ALPHA
                       : MOTECH_GPU_FACTOR_DESTINATION_ALPHA;
    }
    return inverse ? MOTECH_GPU_FACTOR_ONE_MINUS_CONSTANT : MOTECH_GPU_FACTOR_CONSTANT;
}

/** One row of the blend table: A, B, D, the equation and the two factors as symbols, C for the
 *  factor, N for one minus it, 1 for one and Z for zero. */
struct BlendRow {
    int a, b, d;
    MoTechGpuBlendEquation equation;
    char source, destination;
};

void blend_table() {
    const BlendRow rows[] = {
        {kCs, kCd, kCd, MOTECH_GPU_BLEND_ADD, 'C', 'N'},
        {kCs, kZero, kCd, MOTECH_GPU_BLEND_ADD, 'C', '1'},
        {kZero, kCd, kCd, MOTECH_GPU_BLEND_ADD, 'Z', 'N'},
        {kCs, kCd, kZero, MOTECH_GPU_BLEND_SUBTRACT, 'C', 'C'},
        {kCd, kCs, kZero, MOTECH_GPU_BLEND_REVERSE_SUBTRACT, 'C', 'C'},
        {kZero, kCs, kCd, MOTECH_GPU_BLEND_REVERSE_SUBTRACT, 'C', '1'},
        {kZero, kCd, kCs, MOTECH_GPU_BLEND_SUBTRACT, '1', 'C'},
        {kCd, kZero, kCs, MOTECH_GPU_BLEND_ADD, '1', 'C'},
        {kCd, kCs, kCs, MOTECH_GPU_BLEND_ADD, 'N', 'C'},
        {kZero, kCs, kCs, MOTECH_GPU_BLEND_ADD, 'N', 'Z'},
        {kCd, kZero, kZero, MOTECH_GPU_BLEND_ADD, 'Z', 'C'},
        {kCs, kZero, kZero, MOTECH_GPU_BLEND_ADD, 'C', 'Z'},
    };
    for (int c : {kAs, kAd, kFix}) {
        for (const BlendRow &row : rows) {
            GsPixelState s = plain();
            s.abe = true;
            s.ab_a = row.a;
            s.ab_b = row.b;
            s.ab_d = row.d;
            s.ab_c = c;
            s.fix = 0x40;
            const auto blend = gs_blend(s);
            CHECK(blend && blend->enabled && blend->equation == row.equation);
            CHECK(blend && blend->source == factor(row.source, c));
            CHECK(blend && blend->destination == factor(row.destination, c));
            CHECK(blend && blend->constant == 0.5f && blend->source_scale == 1.0f);
        }
        // A equal to B leaves D alone: opaque, no write, or zero.
        GsPixelState same = plain();
        same.abe = true;
        same.ab_c = c;
        same.ab_a = same.ab_b = kCs;
        same.ab_d = kCs;
        CHECK(gs_blend(same) && !gs_blend(same)->enabled);
        same.ab_d = kCd;
        CHECK(gs_blend(same)->destination == MOTECH_GPU_FACTOR_ONE &&
              gs_blend(same)->source == MOTECH_GPU_FACTOR_ZERO);
        same.ab_d = kZero;
        CHECK(gs_blend(same)->source == MOTECH_GPU_FACTOR_ZERO &&
              gs_blend(same)->destination == MOTECH_GPU_FACTOR_ZERO);
        // A zero minus a color is zero after the clamp.
        for (int b : {kCs, kCd}) {
            GsPixelState zero = plain();
            zero.abe = true;
            zero.ab_c = c;
            zero.ab_a = kZero;
            zero.ab_b = b;
            zero.ab_d = kZero;
            CHECK(gs_blend(zero)->source == MOTECH_GPU_FACTOR_ZERO &&
                  gs_blend(zero)->destination == MOTECH_GPU_FACTOR_ZERO);
        }
        // Destination in A and D against a source in B cannot be written.
        for (int b : {kCs, kZero}) {
            GsPixelState lost = plain();
            lost.abe = true;
            lost.ab_c = c;
            lost.ab_a = kCd;
            lost.ab_b = b;
            lost.ab_d = kCd;
            CHECK(!gs_blend(lost));
        }
        // One plus C folds into the source scale for a fixed C and is lost for the others.
        for (int b : {kCd, kZero}) {
            GsPixelState fold = plain();
            fold.abe = true;
            fold.ab_c = c;
            fold.ab_a = kCs;
            fold.ab_b = b;
            fold.ab_d = kCs;
            fold.fix = 0x40;
            const auto blend = gs_blend(fold);
            CHECK((c == kFix) == blend.has_value());
            CHECK(!blend || blend->source_scale == 1.5f);
        }
    }
    // A blend that is off is no blend, and a reserved value fails fast.
    CHECK(!gs_blend(plain())->enabled);
    GsPixelState reserved = plain();
    reserved.abe = true;
    reserved.ab_a = 3;
    CHECK(throws([&] { (void)gs_blend(reserved); }));
    reserved.ab_a = 0;
    reserved.ab_c = 3;
    CHECK(throws([&] { (void)gs_blend(reserved); }));
}

void compare_tables() {
    const MoTechGpuCompare alpha[] = {MOTECH_GPU_COMPARE_NEVER,   MOTECH_GPU_COMPARE_ALWAYS,
                                      MOTECH_GPU_COMPARE_LESS,    MOTECH_GPU_COMPARE_LESS_EQUAL,
                                      MOTECH_GPU_COMPARE_EQUAL,   MOTECH_GPU_COMPARE_GREATER_EQUAL,
                                      MOTECH_GPU_COMPARE_GREATER, MOTECH_GPU_COMPARE_NOT_EQUAL};
    for (int mode = 0; mode < 8; ++mode) {
        CHECK(gs_alpha_compare(mode) == alpha[mode]);
    }
    CHECK(throws([] { (void)gs_alpha_compare(8); }) && throws([] { (void)gs_alpha_compare(-1); }));
    CHECK(gs_depth_compare(0) == MOTECH_GPU_COMPARE_NEVER &&
          gs_depth_compare(1) == MOTECH_GPU_COMPARE_ALWAYS);
    CHECK(gs_depth_compare(2) == MOTECH_GPU_COMPARE_GREATER_EQUAL &&
          gs_depth_compare(3) == MOTECH_GPU_COMPARE_GREATER);
    CHECK(throws([] { (void)gs_depth_compare(4); }));
}

void target_sizes() {
    struct Shape {
        uint32_t fbw;
        int rows;
    };
    for (const Shape shape : {Shape{10, 448}, Shape{21, 777}, Shape{7, 1999}, Shape{1, 1}}) {
        for (int percent : {50, 100, 150, 200}) {
            const sys::Size size =
                gs_target_size(shape.fbw, shape.rows, sys::percent_scale(percent));
            CHECK(size.w == std::max(int(shape.fbw) * 64 * percent / 100, 1));
            CHECK(size.h == std::max(shape.rows * percent / 100, 1));
        }
    }
    CHECK(gs_target_size(0, 0, {1, 2}).w == 1 && gs_target_size(0, 0, {1, 2}).h == 1);
    CHECK(throws([] { (void)gs_target_size(10, 448, {0, 1}); }));
    // The bridge makes the target at the asked scale, and a change resizes it in place.
    for (int percent : {50, 100, 150, 200}) {
        fresh();
        gs_gpu_set_scale(sys::percent_scale(percent));
        const GsTarget t = make_target();
        gs_gpu_draw(sprite(t, 10, 10, 20, 20, plain()));
        (void)show_field(t, 640, 448);
        const auto created = g_record.of(MOTECH_GPU_CREATE_TARGET);
        CHECK(created.size() == 1 && created[0].as.target.with_depth);
        // The target is made as tall as the draw reaches, and the display grows it to its rows.
        CHECK(created[0].as.target.width == 640 * percent / 100 &&
              created[0].as.target.height == 20 * percent / 100);
        const auto shown = g_record.of(MOTECH_GPU_RESIZE_TARGET);
        CHECK(shown.size() == 1 && shown[0].as.target.height == 448 * percent / 100);
        const auto draws = g_record.draws();
        CHECK(draws.size() == 1 && draws[0].pipeline.scissor.width == 640 * percent / 100);
        CHECK(draws[0].vertices.size() == 6 &&
              draws[0].vertices[0].x == 10.0f * float(percent) / 100.0f);
    }
    CHECK(throws([] { gs_gpu_set_scale({0, 1}); }) && throws([] { gs_gpu_set_scale({1, 0}); }));
    fresh();
    const GsTarget t = make_target();
    gs_gpu_draw(sprite(t, 0, 0, 8, 8, plain()));
    gs_gpu_set_scale({200, 100});
    gs_gpu_draw(sprite(t, 0, 0, 8, 8, plain()));
    (void)show_field(t, 640, 448);
    const auto resized = g_record.of(MOTECH_GPU_RESIZE_TARGET);
    // One resize for the scale, one for the rows the display shows.
    CHECK(resized.size() == 2 && resized[0].as.target.width == 1280 &&
          resized[1].as.target.height == 896);
    CHECK(g_record.of(MOTECH_GPU_CREATE_TARGET).size() == 1);
}

/** One display at a size: the target is the width in whole 64 pixel units and the source rectangle
 *  lands at the scale. */
void display_at(uint32_t fbw, int w, int h) {
    const auto fake = std::make_unique<test::FakeGpu>();
    g_device = &g_record;
    gs_gpu_set_scale({});
    registry_clear();
    gs_gpu_reset();
    g_device = fake.get();
    for (int percent : {100, 200}) {
        const sys::Scale scale = sys::percent_scale(percent);
        gs_gpu_set_scale(scale);
        sys::GpuDisplay out;
        const GsDisplay display{0, fbw, 0, 0, 0, w, h, false, 0};
        CHECK(gs_gpu_present(display, out));
        CHECK(out.source.x == 0 && out.source.y == 0);
        CHECK(out.source.w == w * percent / 100 && out.source.h == h * percent / 100);
        CHECK(out.source.w == display_source(display, scale).w && out.rows == h);
        const sys::Size size = gs_target_size(fbw, h, scale);
        CHECK(size.w == int(fbw) * 64 * percent / 100 && size.h == h * percent / 100);
        CHECK(out.source.x + out.source.w <= size.w && out.source.y + out.source.h <= size.h);
        if (percent == 100) {
            // The device holds the width in whole 64 pixel units, at the height of the display.
            CHECK(fake->size_of(out.target).width == int(fbw) * 64 &&
                  fake->size_of(out.target).height == h);
        }
    }
    const auto resized = fake->of(MOTECH_GPU_RESIZE_TARGET);
    CHECK(resized.size() == 1 && resized[0].as.target.width == int(fbw) * 128 &&
          resized[0].as.target.height == h * 2);
    g_device = &g_record;
    gs_gpu_reset();
}

void display_sizes() {
    display_at(21, 1337, 777);
    display_at(7, 419, 1999);
    // A display wider or taller than the GS address span is refused and records nothing.
    fresh();
    sys::GpuDisplay out;
    const size_t before = g_record.replays();
    CHECK(!gs_gpu_present(GsDisplay{0, 63, 0, 0, 0, 4095, 776, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 33, 0, 0, 0, 2049, 448, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 640, 2049, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 0, 448, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 0, 0, 0, 0, 640, 448, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 10, 0, -1, 0, 640, 448, false, 0}, out));
    CHECK(g_record.replays() == before);
    // Two fields name each other when the guest draws fields.
    sys::GpuDisplay first, second;
    CHECK(gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 640, 448, true, 0}, first));
    CHECK(gs_gpu_present(GsDisplay{20, 10, 0, 0, 0, 640, 448, true, 1}, second));
    CHECK(first.other_field == MOTECH_GPU_NO_NAME && second.other_field == first.target);
    CHECK(second.parity == 1 && second.field == first.field + 1 && second.target != first.target);
    // At twice the size the rows of both fields still fit between each other. Above it one field is
    // shown, and the field that is lifted by half a row is drawn where the other one is.
    for (const sys::Scale scale : {sys::Scale{2, 1}, {777, 224}}) {
        fresh();
        gs_gpu_set_scale(scale);
        CHECK(gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 640, 224, true, 0}, first));
        GsTarget lifted = make_target(640, 224, 20);
        lifted.half_row = true;
        g_record.clear();
        gs_gpu_draw(sprite(lifted, 8, 7.5f, 16, 15.5f, plain()));
        CHECK(gs_gpu_present(GsDisplay{20, 10, 0, 0, 0, 640, 224, true, 1}, second));
        const bool woven = scale.num == 2;
        CHECK(second.other_field == (woven ? first.target : MOTECH_GPU_NO_NAME));
        const auto drawn = g_record.draws();
        CHECK(drawn.size() == 1 &&
              drawn[0].vertices[0].y == (woven ? 7.5f : 8.0f) * scale.factor());
    }
}

/** Two scissors that share an edge share no pixel and leave none out, at every odd window. */
void scissors_meet() {
    for (const sys::Scale scale : {sys::Scale{777, 224}, {1999, 224}, {10984, 448}, {1, 2}}) {
        fresh();
        gs_gpu_set_scale(scale);
        const int rows = 224;
        int next = 0;
        for (const int edge : {1, 50, 101, 102, rows}) {
            GsTarget part = make_target(640, rows);
            part.sy0 = next;
            part.sy1 = edge - 1;
            g_record.clear();
            gs_gpu_draw(sprite(part, 1, 0, 639, float(rows), plain()));
            (void)show_field(make_target(640, rows), 640, rows);
            const int64_t from = scale.edge(next), to = scale.edge(edge);
            const auto drawn = g_record.draws();
            CHECK(drawn.size() == (to > from ? 1u : 0u));
            if (!drawn.empty()) {
                const MoTechGpuRect &s = drawn[0].pipeline.scissor;
                CHECK(s.y == from && s.y + s.height == to && s.x == 0);
            }
            next = edge;
        }
    }
}

/** A texture on a target can be wider than the target, since its width is a power of two. Its copy
 *  is as wide as the texture, so a texel stays where the guest looks for it. */
void wide_copy() {
    fresh();
    gs_gpu_draw(sprite(make_target(640, 224, 0x2000), 4, 4, 12, 12, plain()));
    GsDraw read = sprite(make_target(), 0, 0, 640, 224, plain());
    read.texture = texture_of(kNoTexture, 1024, 256);
    read.texture.tbp = 0x2000;
    read.texture.tbw = 10;
    gs_gpu_draw(read);
    (void)show_field(make_target(), 640, 448);
    const auto made = g_record.of(MOTECH_GPU_CREATE_TEXTURE);
    const auto copied = g_record.of(MOTECH_GPU_COPY_TARGET);
    CHECK(made.size() == 1 && made[0].as.texture.width == 1024 && made[0].as.texture.height == 256);
    CHECK(copied.size() == 1 && copied[0].as.copy.rect.width == 640 &&
          copied[0].as.copy.rect.height == 256);
}

/** A color weighed by more than one is drawn in two halves. The second halves wait behind a run of
 *  draws that cover each other, so the run stays in one piece for the device. */
void bright_halves() {
    fresh();
    const GsTarget t = make_target();
    GsPixelState s = plain();
    s.abe = s.zte = true;
    s.ztst = 2;
    s.ab_a = kCs, s.ab_b = kZero, s.ab_c = kAs, s.ab_d = kZero;
    for (const float x : {1.0f, 5.0f, 9.0f}) {
        gs_gpu_draw(sprite(t, x, 1, x + 8, 9, s, 100, 100, 100, 192));
    }
    gs_gpu_draw(sprite(t, 20, 1, 28, 9, s, 100, 100, 100, 128));
    s.ab_d = kCd;
    gs_gpu_draw(sprite(t, 20, 1, 28, 9, s, 100, 100, 100, 128));
    (void)show_field(t, 640, 448);
    const auto draws = g_record.draws();
    CHECK(draws.size() == 8 && gs_gpu_counters().bright == 3);
    const size_t order[] = {0, 1, 2, 4, 5, 6};
    for (size_t i = 0; draws.size() == 8 && i < std::size(order); ++i) {
        const MoTechGpuPipeline &p = draws[order[i]].pipeline;
        const bool second = i >= 3;
        CHECK(draws[order[i]].vertices[0].a == 0.75f);
        CHECK(p.blend.source == MOTECH_GPU_FACTOR_SOURCE_ALPHA);
        CHECK(p.blend.destination == (second ? MOTECH_GPU_FACTOR_ONE : MOTECH_GPU_FACTOR_ZERO));
        CHECK((p.depth_write != 0) == !second);
        CHECK(p.depth_compare ==
              (second ? MOTECH_GPU_COMPARE_EQUAL : MOTECH_GPU_COMPARE_GREATER_EQUAL));
        CHECK(((p.color_mask & kAlphaBit) != 0) == !second);
    }
}

/** What the report says of the bright draws. */
unsigned long long reported_bright() {
    char text[2048] = {};
    std::FILE *out = ::fmemopen(text, sizeof text, "w");
    CHECK(out != nullptr);
    if (!out) {
        return ~0ull;
    }
    gs_gpu_report(out);
    CHECK(std::fclose(out) == 0);
    const char *at = std::strstr(text, " bright ");
    unsigned long long count = ~0ull;
    CHECK(at && std::sscanf(at, " bright %llu", &count) == 1);
    return count;
}

/** The report counts a draw as bright only when its source alpha passes 128, which is one. */
void bright_report() {
    GsPixelState s = plain();
    s.abe = true;
    s.ab_a = kCs, s.ab_b = kZero, s.ab_c = kAs, s.ab_d = kCd;
    for (const float alpha : {0.0f, 64.0f, 127.0f, 128.0f, 129.0f, 192.0f, 255.0f}) {
        fresh();
        CHECK(reported_bright() == 0);
        for (const float x : {1.0f, 20.0f}) {
            gs_gpu_draw(sprite(make_target(), x, 1, x + 8, 9, s, 100, 100, 100, alpha));
        }
        const uint64_t bright = alpha > 128.0f ? 2 : 0;
        CHECK(gs_gpu_counters().bright == bright && reported_bright() == bright);
    }
}

void clears_and_cache() {
    fresh();
    const GsTarget t = make_target();
    GsPixelState s = plain();
    gs_gpu_draw(sprite(t, 0, 0, 640, 448, s, 0x20, 0x40, 0x60, 0x80));
    gs_gpu_draw(sprite(t, 8, 8, 24, 24, s));
    (void)show_field(t, 640, 448);
    const auto passes = g_record.of(MOTECH_GPU_PASS);
    CHECK(passes.size() == 1 && passes[0].as.pass.clear_color == 0x80604020u);
    CHECK(passes[0].as.pass.clears_depth && passes[0].as.pass.clear_depth == 0.0f);
    CHECK(passes[0].draws.size() == 1);
    CHECK(gs_gpu_counters().clears == 1 && gs_gpu_counters().passes == 1);
    CHECK(gs_gpu_counters().draws == 2 && gs_gpu_counters().sprites == 2);

    // One texture used by two draws uploads once, a new palette is a new texture and uploads again.
    const std::vector<uint32_t> red(16 * 16, 0xFF0000FFu), green(16 * 16, 0xFF00FF00u);
    GsTexture tex = texture_of(register_texture(16, 16, red), 16, 16);
    GsDraw textured = sprite(t, 0, 0, 16, 16, s);
    textured.texture = tex;
    textured.vertices[0].uv = textured.vertices[1].uv = true;
    textured.vertices[1].s = 16;
    textured.vertices[1].t = 16;
    gs_gpu_draw(textured);
    gs_gpu_draw(textured);
    CHECK(gs_gpu_counters().texture_uploads == 1 && gs_gpu_counters().texture_bytes == 1024);
    textured.texture = texture_of(register_texture(16, 16, green), 16, 16);
    gs_gpu_draw(textured);
    CHECK(gs_gpu_counters().texture_uploads == 2);
    // A registry clear is a new epoch, so the same content uploads again.
    registry_clear();
    textured.texture = texture_of(register_texture(16, 16, red), 16, 16);
    gs_gpu_draw(textured);
    CHECK(gs_gpu_counters().texture_uploads == 3);
    (void)show_field(t, 640, 448);
    CHECK(g_record.of(MOTECH_GPU_CREATE_TEXTURE).size() == 3);
    CHECK(g_record.of(MOTECH_GPU_DESTROY_TEXTURE).size() == 2);
    const auto draws = g_record.draws();
    CHECK(draws.size() == 5 &&
          draws[1].pipeline.sampler.texture == draws[2].pipeline.sampler.texture);
    CHECK(draws[3].pipeline.sampler.texture != draws[1].pipeline.sampler.texture);
    CHECK(draws[1].pipeline.textured && draws[1].vertices[4].s == 1.0f &&
          draws[1].vertices[4].t == 1.0f);
    // The levels of a mip chain upload as levels of one texture.
    fresh();
    const std::vector<uint32_t> small(8 * 8, 0xFFFFFFFFu);
    GsTexture chain = texture_of(register_texture(16, 16, red), 16, 16);
    chain.levels[1] = register_texture(8, 8, small);
    chain.max_level = 1;
    chain.min_filter = 3;
    textured.texture = chain;
    gs_gpu_draw(textured);
    (void)show_field(t, 640, 448);
    const auto created = g_record.of(MOTECH_GPU_CREATE_TEXTURE);
    CHECK(created.size() == 1 && created[0].as.texture.levels == 2);
    const auto uploads = g_record.of(MOTECH_GPU_UPLOAD_TEXTURE);
    CHECK(uploads.size() == 2 && uploads[0].as.upload.level == 0 &&
          uploads[1].as.upload.level == 1);
    CHECK(g_record.draws()[0].pipeline.sampler.mip_linear);
}

/** The columns a recorded draw covers. */
struct Columns {
    float x0, x1;
};
Columns columns_of(const test::RecordedDraw &draw) {
    Columns c{draw.vertices[0].x, draw.vertices[0].x};
    for (const MoTechGpuVertex &v : draw.vertices) {
        c = {std::min(c.x0, v.x), std::max(c.x1, v.x)};
    }
    return c;
}

bool covers(const test::RecordedDraw &draw, float x0, float x1) {
    const Columns c = columns_of(draw);
    return std::fabs(c.x0 - x0) < 0.01f && std::fabs(c.x1 - x1) < 0.01f;
}

/** A triangle in perspective behind a depth test, as the world is drawn. */
GsDraw world(const GsTarget &t) {
    GsDraw d{};
    d.kind = GsPrimitive::Triangle;
    d.vertex_count = 3;
    d.vertices[0] = vertex(0, 0);
    d.vertices[1] = vertex(600, 0);
    d.vertices[2] = vertex(0, 400);
    d.vertices[1].q = 0.5f;
    d.vertices[1].z = 100;
    d.target = t;
    d.state = plain();
    d.state.zte = true;
    d.state.ztst = 2;
    return d;
}

/** Records one field over a shown display and returns its draws, one per primitive. */
std::vector<test::RecordedDraw> field_at(float aspect_scale, bool corners,
                                         const std::vector<GsDraw> &draws,
                                         float safe_percent = 0.0f) {
    const GsTarget t = make_target();
    gs_gpu_set_layout(gs_2d_squeeze(aspect_scale), corners, safe_percent);
    (void)show_field(t, 640, 448);
    g_record.clear();
    std::vector<test::RecordedDraw> out;
    for (const GsDraw &d : draws) {
        gs_gpu_draw(d);
    }
    (void)show_field(t, 640, 448);
    gs_gpu_set_layout(1.0f, true, 0.0f);
    // The device may have been handed neighbors as one call, so split them back into primitives.
    for (const test::RecordedDraw &call : g_record.draws()) {
        const size_t each = call.pipeline.textured || call.vertices.size() % 6 == 0 ? 6 : 3;
        for (size_t i = 0; i < call.vertices.size(); i += each) {
            test::RecordedDraw one = call;
            one.vertices.assign(call.vertices.begin() + std::ptrdiff_t(i),
                                call.vertices.begin() + std::ptrdiff_t(i + each));
            out.push_back(one);
        }
    }
    return out;
}

/** Counts the recorded primitives that cover the columns. */
int at_columns(const std::vector<test::RecordedDraw> &draws, float x0, float x1) {
    return int(std::count_if(draws.begin(), draws.end(),
                             [&](const test::RecordedDraw &d) { return covers(d, x0, x1); }));
}

/** The view scales of 4:3, of a picture twice as wide, and of 16:9, 21:9 and 32:9, which a 48:9
 *  output is held to. */
constexpr float kBase = 1.0f, kHalf = 2.0f, kWide = 4.0f / 3.0f, kCinema = (64.0f / 27.0f) * 0.75f,
                kSuper = 8.0f / 3.0f;

void flat_squeeze_factor() {
    for (const float same : {1.0f, 1.001f}) {
        CHECK(gs_2d_squeeze(same) == 1.0f);
    }
    CHECK(std::fabs(gs_2d_squeeze(kWide) - 0.75f) < 0.001f);
    CHECK(std::fabs(gs_2d_squeeze(kCinema) - 0.5625f) < 0.001f);
    CHECK(std::fabs(gs_2d_squeeze(kSuper) - 0.375f) < 0.001f);
    CHECK(throws([] { gs_gpu_set_layout(0.0f, true, 0.0f); }));
    CHECK(throws([] { gs_gpu_set_layout(1.5f, true, 0.0f); }));
    CHECK(throws([] { gs_gpu_set_layout(1.0f, true, 16.0f); }));
}

void flat_hud_anchors() {
    fresh();
    const GsTarget t = make_target();
    const GsPixelState s = plain();
    // Two glyphs of one badge at the left, a centre mark, and an ammo count at the right.
    const std::vector<GsDraw> hud{world(t), sprite(t, 20, 20, 36, 36, s),
                                  sprite(t, 40, 20, 56, 36, s), sprite(t, 312, 216, 328, 232, s),
                                  sprite(t, 580, 400, 620, 420, s)};
    const auto same = field_at(kBase, true, hud);
    CHECK(at_columns(same, 20, 36) == 1 && at_columns(same, 580, 620) == 1);
    CHECK(at_columns(same, 0, 600) == 1);
    const auto wide = field_at(kHalf, true, hud);
    CHECK(at_columns(wide, 0, 600) == 1);
    CHECK(at_columns(wide, 10, 18) == 1 && at_columns(wide, 20, 28) == 1);
    CHECK(at_columns(wide, 316, 324) == 1 && at_columns(wide, 610, 630) == 1);
    const auto centred = field_at(kHalf, false, hud);
    CHECK(at_columns(centred, 170, 178) == 1 && at_columns(centred, 450, 470) == 1);
    const auto cinema = field_at(kWide, true, hud);
    CHECK(at_columns(cinema, 15, 27) == 1 && at_columns(cinema, 595, 625) == 1);
}

void flat_hud_safe_zone() {
    fresh();
    const GsTarget t = make_target();
    const GsPixelState s = plain();
    const std::vector<GsDraw> hud{world(t), sprite(t, 20, 20, 36, 36, s),
                                  sprite(t, 40, 20, 56, 36, s), sprite(t, 312, 216, 328, 232, s),
                                  sprite(t, 580, 400, 620, 420, s)};
    // A tenth of each side moves the corners in by 64 columns and leaves the centre mark.
    const auto inset = field_at(kBase, true, hud, 10.0f);
    CHECK(at_columns(inset, 84, 100) == 1 && at_columns(inset, 104, 120) == 1);
    CHECK(at_columns(inset, 312, 328) == 1 && at_columns(inset, 516, 556) == 1);
    // Squeezed into the middle, the elements are already clear of the sides.
    const auto centred = field_at(kHalf, false, hud, 10.0f);
    CHECK(at_columns(centred, 170, 178) == 1 && at_columns(centred, 450, 470) == 1);
}

void flat_menu_pillarbox() {
    fresh();
    const GsTarget t = make_target();
    const GsPixelState s = plain();
    const std::vector<uint32_t> art(16 * 16, 0xFFFFFFFFu);
    GsDraw backdrop = sprite(t, 0, 0, 640, 448, s);
    backdrop.texture = texture_of(register_texture(16, 16, art), 16, 16);
    backdrop.vertices[0].uv = backdrop.vertices[1].uv = true;
    backdrop.vertices[1].s = backdrop.vertices[1].t = 16;
    const GsDraw fade = sprite(t, 0, 100, 640, 120, s);
    const GsDraw item = sprite(t, 40, 200, 140, 220, s);
    // With no world behind it the screen keeps one 4 by 3 box, with black at both sides.
    const auto full_hd = field_at(kWide, true, {backdrop, item, fade});
    CHECK(full_hd.size() == 5);
    CHECK(at_columns(full_hd, 0, 80) == 1 && at_columns(full_hd, 560, 640) == 1);
    CHECK(at_columns(full_hd, 110, 185) >= 1);
    const auto draws = field_at(kHalf, true, {backdrop, item, fade});
    CHECK(draws.size() == 5);
    CHECK(at_columns(draws, 0, 160) == 1 && at_columns(draws, 480, 640) == 1);
    CHECK(at_columns(draws, 160, 480) == 1 && at_columns(draws, 180, 230) == 1);
    CHECK(at_columns(draws, 0, 640) == 1);
    CHECK(draws[0].vertices[0].r == 0.0f && draws[1].vertices[0].r == 0.0f);
    const auto same = field_at(kBase, true, {backdrop, item, fade});
    CHECK(same.size() == 3 && at_columns(same, 0, 640) == 2 && at_columns(same, 40, 140) == 1);
}

void flat_scissor_follows() {
    fresh();
    GsTarget radar = make_target();
    radar.sx0 = 20;
    radar.sx1 = 83;
    const auto draws =
        field_at(kHalf, true, {world(make_target()), sprite(radar, 20, 20, 84, 84, plain())});
    CHECK(at_columns(draws, 10, 42) == 1);
    const auto placed = std::find_if(draws.begin(), draws.end(),
                                     [](const test::RecordedDraw &d) { return covers(d, 10, 42); });
    CHECK(placed != draws.end() && placed->pipeline.scissor.x == 10 &&
          placed->pipeline.scissor.width == 32);
}

/** A triangle square to the view that always passes the depth test, as dlSetZB 0 and 1 set it. */
GsDraw facing(const GsTarget &t, uint32_t z, bool masked) {
    GsDraw d{};
    d.kind = GsPrimitive::Triangle;
    d.vertex_count = 3;
    d.vertices[0] = vertex(560, 300);
    d.vertices[1] = vertex(600, 300);
    d.vertices[2] = vertex(560, 340);
    for (GsVertex &v : d.vertices) {
        v.z = z;
        v.q = 0.25f;
    }
    d.target = t;
    d.target.zmsk = masked;
    d.state = plain();
    d.state.zte = true;
    d.state.ztst = 1;
    return d;
}

/** The first pass of the weapon in the hand always passes the depth test and leaves its depth. Its
 *  faces square to the view stay on the weapon, while 2D triangles are placed. */
void flat_weapon_faces_stay() {
    fresh();
    const GsTarget t = make_target();
    constexpr uint32_t kWeaponDepth = 40000;
    const std::vector<GsDraw> weapon{world(t), facing(t, kWeaponDepth, false)};
    CHECK(at_columns(field_at(kHalf, true, weapon), 560, 600) == 1);
    CHECK(at_columns(field_at(kHalf, false, weapon), 560, 600) == 1);
    CHECK(at_columns(field_at(kWide, true, weapon), 560, 600) == 1);
    CHECK(at_columns(field_at(kBase, true, weapon, 10.0f), 560, 600) == 1);
    // A 2D triangle masks the depth or lies at the nearest one.
    for (const GsDraw &hud : {facing(t, kWeaponDepth, true), facing(t, UINT32_MAX, false)}) {
        CHECK(at_columns(field_at(kHalf, true, {world(t), hud}), 600, 620) == 1);
        CHECK(at_columns(field_at(kHalf, false, {world(t), hud}), 440, 460) == 1);
    }
}

/** A textured sprite that masks the depth, passes every depth test and adds or blends its color, as
 *  zbtestGfx and hudGfx of the guest draw theirs. */
GsDraw overlay(float x0, float x1, bool adds) {
    GsTarget t = make_target();
    t.zmsk = true;
    GsPixelState s = plain();
    s.zte = s.abe = true;
    s.ztst = 1;
    s.ab_a = kCs, s.ab_b = adds ? kZero : kCd, s.ab_c = kAs, s.ab_d = kCd;
    GsDraw d = sprite(t, x0, 100, x1, 140, s, 127, 127, 127, 64);
    const std::vector<uint32_t> texels(16 * 16, 0xFFFFFFFFu);
    d.texture = texture_of(register_texture(16, 16, texels), 16, 16);
    for (GsVertex &v : d.vertices) {
        v.uv = true;
        v.z = UINT32_MAX;
    }
    d.vertices[1].s = d.vertices[1].t = 16;
    return d;
}

/** The glow of a lamp keeps its middle where the guest projected the lamp and joins no element of
 *  the HUD, while a HUD icon of the same depth state is placed. */
void flat_lamp_glows_stay() {
    fresh();
    const GsDraw far = world(make_target());
    // Glows left and right of the middle, and an icon of the HUD that touches the left one.
    const std::vector<GsDraw> lit{far, overlay(60, 100, true), overlay(540, 580, true),
                                  overlay(20, 60, false)};
    for (const bool corners : {true, false}) {
        const auto half = field_at(kHalf, corners, lit);
        CHECK(at_columns(half, 70, 90) == 1 && at_columns(half, 550, 570) == 1);
        CHECK(at_columns(half, corners ? 10.0f : 170.0f, corners ? 30.0f : 190.0f) == 1);
        const auto wide = field_at(kWide, corners, lit);
        CHECK(at_columns(wide, 65, 95) == 1 && at_columns(wide, 545, 575) == 1);
        CHECK(at_columns(wide, corners ? 15.0f : 95.0f, corners ? 45.0f : 125.0f) == 1);
    }
    // The safe zone moves the icon alone, and a 4 by 3 picture leaves all of them.
    const auto inset = field_at(kBase, true, lit, 10.0f);
    CHECK(at_columns(inset, 60, 100) == 1 && at_columns(inset, 540, 580) == 1);
    CHECK(at_columns(inset, 84, 124) == 1);
    const auto same = field_at(kBase, true, lit);
    CHECK(at_columns(same, 60, 100) == 1 && at_columns(same, 20, 60) == 1);
}

/** With no world behind it a sprite that adds its color is part of a menu, as the flares of the
 *  logo are, and goes into the box of the menu. */
void flat_menu_flares_follow() {
    fresh();
    const auto menu = field_at(kHalf, true, {overlay(60, 100, true)});
    CHECK(at_columns(menu, 190, 210) == 1);
}

/** A damage flash: a fan of flat triangles around the middle that spills past both sides. */
std::vector<GsDraw> flash(const GsTarget &t) {
    constexpr std::array<std::pair<float, float>, 8> rim{{{800, 224},
                                                          {660, 448},
                                                          {320, 448},
                                                          {-20, 448},
                                                          {-160, 224},
                                                          {-20, 0},
                                                          {320, 0},
                                                          {660, 0}}};
    std::vector<GsDraw> fan;
    for (size_t i = 0; i < rim.size(); ++i) {
        GsDraw d{};
        d.kind = GsPrimitive::Triangle;
        d.vertex_count = 3;
        d.vertices[0] = vertex(320, 224);
        d.vertices[1] = vertex(rim[i].first, rim[i].second);
        d.vertices[2] = vertex(rim[(i + 1) % rim.size()].first, rim[(i + 1) % rim.size()].second);
        d.target = t;
        d.target.zmsk = true;
        d.state = plain();
        fan.push_back(d);
    }
    return fan;
}

void flat_hud_through_flash() {
    fresh();
    const GsTarget t = make_target();
    const GsPixelState s = plain();
    std::vector<GsDraw> draws{world(t), sprite(t, 20, 20, 56, 36, s),
                              sprite(t, 580, 400, 620, 420, s)};
    const std::vector<GsDraw> fan = flash(t);
    draws.insert(draws.end(), fan.begin(), fan.end());
    // The HUD stays where it is without the flash, and the flash keeps the whole width.
    for (const bool corners : {true, false}) {
        const auto wide = field_at(kHalf, corners, draws);
        CHECK(at_columns(wide, corners ? 10.0f : 170.0f, corners ? 28.0f : 188.0f) == 1);
        CHECK(at_columns(wide, corners ? 610.0f : 450.0f, corners ? 630.0f : 470.0f) == 1);
        Columns reach{320, 320};
        for (const test::RecordedDraw &d : wide) {
            const Columns c = columns_of(d);
            reach = {std::min(reach.x0, c.x0), std::max(reach.x1, c.x1)};
        }
        CHECK(reach.x0 == -160.0f && reach.x1 == 800.0f);
    }
}

void target_pages() {
    fresh();
    const GsTarget main = make_target();
    const GsTarget side = make_target(64, 64, 0x2000);
    GsPixelState s = plain();
    gs_gpu_draw(sprite(side, 4, 4, 12, 12, s));
    GsDraw read = sprite(main, 0, 0, 64, 64, s);
    read.texture = texture_of(kNoTexture, 64, 64);
    read.texture.tbp = 0x2000;
    read.texture.tbw = 10;
    gs_gpu_draw(read);
    gs_gpu_draw(read);
    CHECK(gs_gpu_counters().target_copies == 1 && gs_gpu_counters().readbacks == 0);
    gs_gpu_draw(sprite(side, 4, 4, 12, 12, s)); // the pages changed, so the next read copies again
    gs_gpu_draw(read);
    CHECK(gs_gpu_counters().target_copies == 2);
    // A format the target does not hold is counted and drawn with no texture.
    read.texture.psm = 2;
    gs_gpu_draw(read);
    CHECK(gs_gpu_counters().unsupported_texture == 1);
    (void)show_field(main, 640, 448);
    const auto copies = g_record.of(MOTECH_GPU_COPY_TARGET);
    CHECK(copies.size() == 2 && copies[0].as.copy.rect.width == 64 &&
          copies[0].as.copy.rect.height == 64);
    CHECK(g_record.of(MOTECH_GPU_READBACK).empty());
    CHECK(gs_gpu_target_covers(0, 0x2000, 10, {64, 64}) &&
          !gs_gpu_target_covers(0, 0x9000, 10, {64, 64}));
    // A guest write into target pages uploads, and a guest read needs a readback.
    const std::vector<uint32_t> pixels(64, 0xFF112233u);
    gs_gpu_vram_written(0, 0x2000, 64, {4, 4, 8, 8}, pixels);
    CHECK(gs_gpu_counters().target_uploads == 0 && gs_gpu_counters().unsupported_alias == 1);
    gs_gpu_vram_written(0, 0x2000, 10, {4, 4, 8, 8}, pixels);
    CHECK(gs_gpu_counters().target_uploads == 1);
    gs_gpu_vram_written(0, 0x9000, 10, {4, 4, 8, 8}, pixels);
    CHECK(gs_gpu_counters().target_uploads == 1);
    const auto back = gs_gpu_vram_needed(0, 0x2000, 10, {0, 0, 16, 4});
    CHECK(back.size() == 64 && gs_gpu_counters().readbacks == 1);
    CHECK(gs_gpu_vram_needed(0, 0x9000, 10, {0, 0, 16, 4}).empty());
    const auto uploaded = g_record.of(MOTECH_GPU_UPLOAD_TARGET);
    CHECK(uploaded.size() == 1 && uploaded[0].pixels.size() == 64 &&
          uploaded[0].as.upload.rect.x == 4);
}

void state_paths() {
    fresh();
    const GsTarget t = make_target();
    GsPixelState s = plain();
    // The alpha fail modes: keep discards, the others add a draw of the failing fragments.
    s.ate = true;
    s.atst = 5;
    s.aref = 0x40;
    for (int afail = 0; afail < 4; ++afail) {
        g_record.clear();
        s.afail = afail;
        gs_gpu_draw(sprite(t, 1, 1, 9, 9, s));
        (void)show_field(t, 640, 448);
        const auto draws = g_record.draws();
        CHECK(draws.size() == (afail == 0 ? 1u : 2u));
        CHECK(draws[0].pipeline.alpha_test && draws[0].pipeline.alpha_reference == 0.5f);
        CHECK(draws[0].pipeline.alpha_compare == MOTECH_GPU_COMPARE_GREATER_EQUAL);
        if (afail == 0) {
            continue;
        }
        CHECK(draws[1].pipeline.alpha_compare == MOTECH_GPU_COMPARE_LESS);
        CHECK((draws[1].pipeline.depth_write != 0) == (afail == 2));
        const uint32_t mask = draws[1].pipeline.color_mask;
        CHECK((mask != 0) == (afail != 2) && ((mask & kAlphaBit) != 0) == (afail == 1));
    }
    // The depth test, the depth mask and the mask of whole channels.
    s = plain();
    s.zte = true;
    s.ztst = 2;
    GsTarget masked = t;
    masked.fbmask = 0x00FF0000u;
    g_record.clear();
    gs_gpu_draw(sprite(masked, 1, 1, 9, 9, s));
    masked.zmsk = true;
    masked.fbmask = 0x12345678u;
    gs_gpu_draw(sprite(masked, 1, 1, 9, 9, s));
    (void)show_field(t, 640, 448);
    const auto draws = g_record.draws();
    CHECK(draws.size() == 2 && draws[0].pipeline.depth_test && draws[0].pipeline.depth_write);
    CHECK(draws[0].pipeline.depth_compare == MOTECH_GPU_COMPARE_GREATER_EQUAL);
    CHECK(draws[0].pipeline.color_mask == (kEveryBit & ~kBlueBit));
    CHECK(!draws[1].pipeline.depth_write && draws[1].pipeline.color_mask == kEveryBit);
    CHECK(gs_gpu_counters().unsupported_mask == 1);
    // Fog, FBA and the features that are counted and drawn as if off.
    s = plain();
    s.fge = s.fba = true;
    s.fogcol = 0xFF8040u;
    s.date = s.pabe = s.abe = true;
    s.ab_a = kCd, s.ab_b = kCs, s.ab_d = kCd;
    s.colclamp = false;
    g_record.clear();
    gs_gpu_draw(sprite(t, 1, 1, 9, 9, s));
    (void)show_field(t, 640, 448);
    const auto last = g_record.draws();
    CHECK(last.size() == 1 && last[0].pipeline.fog && last[0].pipeline.force_alpha);
    CHECK(last[0].pipeline.fog_color[0] == 0x40 / 255.0f &&
          last[0].pipeline.fog_color[1] == 0x80 / 255.0f);
    CHECK(!last[0].pipeline.blend.enabled);
    const auto &c = gs_gpu_counters();
    CHECK(c.unsupported_blend == 1 && c.unsupported_date == 1 && c.unsupported_pabe == 1);
    CHECK(c.unsupported_colclamp == 1);
}

void depth_alias() {
    fresh();
    const GsTarget color = make_target();
    GsPixelState s = plain();
    s.zte = true;
    s.ztst = 2;
    gs_gpu_draw(sprite(color, 1, 1, 9, 9, s));
    // The depth buffer sits at the base the draw named. A flat sprite over it clears the depth.
    GsTarget alias = make_target(640, 448, 0x3000);
    gs_gpu_draw(sprite(alias, 0, 0, 640, 448, plain()));
    CHECK(gs_gpu_counters().clears == 1 && gs_gpu_counters().unsupported_alias == 0);
    // Anything else drawn into those pages reuses them as a color buffer. That ends the depth, and
    // the draw goes into a target of its own.
    GsPixelState blend = plain();
    blend.abe = true;
    blend.ab_a = kCs;
    blend.ab_b = kCd;
    blend.ab_d = kCd;
    gs_gpu_draw(sprite(alias, 0, 0, 16, 16, blend));
    CHECK(gs_gpu_counters().unsupported_alias == 0);
    (void)show_field(color, 640, 448);
    CHECK(g_record.of(MOTECH_GPU_CREATE_TARGET).size() == 2);
    const auto passes = g_record.of(MOTECH_GPU_PASS);
    CHECK(passes.size() == 3 && !passes[1].as.pass.clears_color && passes[1].as.pass.clears_depth);
    CHECK(passes[1].as.pass.color == passes[0].as.pass.color &&
          passes[2].as.pass.color != passes[0].as.pass.color);
    // The depth is gone, so a flat sprite over those pages no longer clears the first target.
    gs_gpu_draw(sprite(alias, 0, 0, 640, 448, plain()));
    CHECK(gs_gpu_counters().unsupported_alias == 0);
}

/** A clear of a buffer nothing else touched makes no target. It runs over the rows the first draw
 *  of the buffer reaches, and a scissor wider than the pixels drawn claims no pages. */
void pending_clear() {
    fresh();
    const GsTarget wide = make_target(1025, 1025, 0, 16);
    gs_gpu_draw(sprite(wide, 0, 0, 1024, 1024, plain()));
    CHECK(!gs_gpu_target_covers(0, 0, 16, {64, 64}) && gs_gpu_counters().clears == 0);
    GsPixelState s = plain();
    s.abe = true;
    s.ab_a = kCs;
    s.ab_b = kCd;
    s.ab_d = kCd;
    gs_gpu_draw(sprite(wide, 0, 0, 32, 16, s));
    (void)show_field(wide, 32, 16);
    const auto created = g_record.of(MOTECH_GPU_CREATE_TARGET);
    CHECK(created.size() == 1 && created[0].as.target.height == 16 &&
          gs_gpu_counters().clears == 1);
    CHECK(!gs_gpu_target_covers(0, 0x2000, 10, {64, 64}));
}

/** Sprites that differ only in registers no stage reads share one GL call. The same draws with the
 *  old registers left in their pipelines take a call each. A state seen before is not planned
 *  again. */
void calls_and_plans() {
    constexpr uint32_t kSprites = 100;
    fresh();
    const GsTarget t = make_target();
    GsPixelState s = plain();
    s.abe = true;
    s.ab_a = kCs, s.ab_b = kCd, s.ab_c = kAs, s.ab_d = kCd;
    const sys::GpuCounters before = sys::gpu_counters();
    for (uint32_t i = 0; i < kSprites; ++i) {
        s.fogcol = i;   // fog is off
        s.fix = int(i); // C is the source alpha
        gs_gpu_draw(sprite(t, float(i), 1, float(i + 4), 9, s));
    }
    (void)show_field(t, 640, 448);
    const uint64_t calls = sys::gpu_counters().draw_calls - before.draw_calls;
    const auto recorded = g_record.draws();
    CHECK(recorded.size() == kSprites && calls == 1);
    std::vector<MoTechGpuDraw> unread;
    for (uint32_t i = 0; i < recorded.size(); ++i) {
        MoTechGpuPipeline p = recorded[i].pipeline;
        CHECK(p.blend.constant == 0.0f && p.fog_color[0] == 0.0f);
        p.blend.constant = float(i) / 128.0f;
        unread.push_back({p, i * 6, 6});
    }
    CHECK(sys::gpu_call_count(unread) == kSprites);
    CHECK(gs_gpu_counters().plan_misses == kSprites && gs_gpu_counters().plan_hits == 0);
    for (uint32_t i = 0; i < kSprites; ++i) {
        gs_gpu_draw(sprite(t, float(i), 1, float(i + 4), 9, s));
    }
    CHECK(gs_gpu_counters().plan_misses == kSprites && gs_gpu_counters().plan_hits == kSprites);
    std::printf("draw calls for %u sprites: %zu with unread registers kept, %llu without\n",
                kSprites, sys::gpu_call_count(unread), static_cast<unsigned long long>(calls));
}

/** A HUD like field: a grid of cells that take turns between two textures, a blend and an alpha
 *  test with a fail pass, and between them flat cells whose depth test always passes and whose
 * fixed blend keeps the fragment. No cell shares a pixel with another. */
std::vector<GsDraw> mixed_cells(const GsTarget &t, const GsTexture &first,
                                const GsTexture &second) {
    constexpr int kCells = 240, kColumns = 24, kCell = 16;
    std::vector<GsDraw> out;
    for (int i = 0; i < kCells; ++i) {
        const float x = float(i % kColumns * kCell), y = float(i / kColumns * kCell);
        GsDraw d = sprite(t, x, y, x + kCell, y + kCell, plain());
        switch (i % 5) {
        case 0:
            d.texture = first;
            break;
        case 1:
            d.texture = second;
            break;
        case 2:
            d.state.abe = true;
            d.state.ab_a = kCs, d.state.ab_b = kCd, d.state.ab_c = kAs, d.state.ab_d = kCd;
            break;
        case 3:
            d.state.ate = true;
            d.state.atst = 5;
            d.state.aref = 0x40;
            d.state.afail = 1;
            break;
        default:
            d.target.zmsk = true;
            d.state.zte = i % 2 == 0;
            d.state.ztst = 1;
            d.state.abe = i % 3 == 0;
            d.state.ab_a = kCs, d.state.ab_b = kCd, d.state.ab_c = kFix, d.state.ab_d = kCd;
            d.state.fix = 0x80;
            break;
        }
        out.push_back(d);
    }
    return out;
}

/** The pipelines of recorded draws as if their vertices followed one another. */
void append_run(std::vector<MoTechGpuDraw> &run, const test::FakeGpu &device) {
    for (const test::RecordedDraw &r : device.draws()) {
        const uint32_t first = run.empty() ? 0 : run.back().first_vertex + run.back().vertex_count;
        run.push_back({r.pipeline, first, uint32_t(r.vertices.size())});
    }
}

/** Draws of one pipeline that share no pixel with what lies between them share one call, whatever
 *  the size and the present rate. Draws that overlap keep their order. */
void coalesced_calls() {
    constexpr int kTicks = 4;
    const std::vector<uint32_t> texels(size_t(16) * 16, 0x80FFFFFFu);
    for (const sys::Size size : {sys::Size{1337, 777}, {419, 1999}}) {
        for (const int hz : {37, 984}) {
            test::FakeGpu fake;
            fresh(fake);
            const GsTarget t = make_target(size.w, size.h, 0, uint32_t((size.w + 63) / 64));
            const GsTexture first = texture_of(register_texture(16, 16, texels), 16, 16);
            const GsTexture second = texture_of(register_texture(16, 16, texels), 16, 16);
            const std::vector<GsDraw> cells = mixed_cells(t, first, second);
            // Each draw alone gives the calls in the order the guest sent them.
            std::vector<MoTechGpuDraw> sent;
            for (const GsDraw &d : cells) {
                fake.clear();
                gs_gpu_draw(d);
                (void)show_field(t, size.w, size.h);
                append_run(sent, fake);
            }
            const size_t before = sys::gpu_call_count(sent);
            uint64_t calls = 0, binds = 0;
            sys::Pacer pacer;
            for (int tick = 0; tick < kTicks; ++tick) {
                fake.clear();
                const sys::GpuCounters at = sys::gpu_counters();
                for (const GsDraw &d : cells) {
                    gs_gpu_draw(d);
                }
                const sys::GpuDisplay out = show_field(t, size.w, size.h);
                calls = sys::gpu_counters().draw_calls - at.draw_calls;
                binds = sys::gpu_counters().state_changes - at.state_changes;
                std::vector<MoTechGpuDraw> recorded;
                append_run(recorded, fake);
                CHECK(recorded.size() == sent.size() && sys::gpu_call_count(recorded) == calls);
                const uint64_t start = uint64_t(tick) * sys::kNtscFieldNs;
                if (hz <= kTickRateHz) {
                    if (pacer.due(start, uint32_t(hz) * 1000)) {
                        sys::gpu_show(fake.api(), out, size, {}, nullptr);
                    }
                    continue;
                }
                uint64_t last = start;
                while (const uint64_t next = sys::next_extra_present_ns(
                           start, sys::kNtscFieldNs, last, uint32_t(hz) * 1000, 0)) {
                    last = next;
                    sys::gpu_show(fake.api(), out, size, {}, nullptr);
                }
            }
            CHECK(before > 200 && calls <= 8 && binds <= calls);
            std::printf("mixed cells %dx%d at %d Hz: draw calls %zu -> %llu, pipeline binds %zu "
                        "-> %llu\n",
                        size.w, size.h, hz, before, static_cast<unsigned long long>(calls), before,
                        static_cast<unsigned long long>(binds));
        }
    }
    // The same two pipelines over one another alternate as sent.
    fresh();
    const GsTarget t = make_target();
    GsPixelState blend = plain();
    blend.abe = true;
    blend.ab_a = kCs, blend.ab_b = kCd, blend.ab_c = kAs, blend.ab_d = kCd;
    for (int i = 0; i < 8; ++i) {
        gs_gpu_draw(sprite(t, float(i), 1, float(i + 12), 9, i % 2 == 0 ? plain() : blend));
    }
    (void)show_field(t, 640, 448);
    const auto kept = g_record.draws();
    CHECK(kept.size() == 8);
    for (size_t i = 0; i < kept.size(); ++i) {
        CHECK(bool(kept[i].pipeline.blend.enabled) == (i % 2 != 0));
    }
}

/** One list per tick whatever the present rate, and the shows follow the rate. */
void rates() {
    constexpr int kTicks = 60;
    const GsTarget t = make_target();
    for (int hz : {37, 50, 60, 144, 984, 1000}) {
        test::FakeGpu fake;
        fresh(fake);
        sys::Pacer pacer;
        size_t shows = 0;
        for (int tick = 0; tick < kTicks; ++tick) {
            const uint64_t start = uint64_t(tick) * sys::kNtscFieldNs;
            gs_gpu_draw(sprite(t, 1, 1, 9, 9, plain()));
            const sys::GpuDisplay out = show_field(t, 640, 448);
            if (hz > kTickRateHz) {
                uint64_t last = start;
                for (shows += 1; uint64_t next = sys::next_extra_present_ns(
                                     start, sys::kNtscFieldNs, last, uint32_t(hz) * 1000, 0);
                     ++shows) {
                    last = next;
                    sys::gpu_show(fake.api(), out, {640, 448}, {}, nullptr);
                }
            } else if (pacer.due(start, uint32_t(hz) * 1000)) {
                ++shows;
                sys::gpu_show(fake.api(), out, {640, 448}, {}, nullptr);
            }
        }
        const double expected = std::floor(double(hz) * kTicks * double(sys::kNtscFieldNs) / 1e9);
        CHECK(fake.replays() == size_t(kTicks));
        CHECK(std::fabs(double(shows) - expected) <=
              double(kTicks) * (hz > kTickRateHz ? 1 : 0) + 1);
        CHECK(hz > kTickRateHz ? fake.shows().size() >= size_t(kTicks) : shows <= size_t(kTicks));
    }
}

/** The recording device with its own allocations left out of the count. */
int (*g_replay)(void *, const MoTechGpuList *) = nullptr;
int (*g_show)(void *, const MoTechGpuShow *) = nullptr;
MoTechGpuApi g_uncounted{};

int uncounted_replay(void *self, const MoTechGpuList *list) {
    const bool was = std::exchange(g_counting, false);
    const int status = g_replay(self, list);
    g_counting = was;
    return status;
}

int uncounted_show(void *self, const MoTechGpuShow *show) {
    const bool was = std::exchange(g_counting, false);
    const int status = g_show(self, show);
    g_counting = was;
    return status;
}

void serve_uncounted() {
    (void)sys::gpu_service(g_uncounted);
}

/** The FNV-1a hash of no bytes, and the factor of one more. */
constexpr uint64_t kHashStart = 14695981039346656037ull, kHashStep = 1099511628211ull;

/** Folds the bytes of one value into a hash. */
template <class T> void put(uint64_t &hash, const T &value) {
    uint8_t bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    for (const uint8_t byte : bytes) {
        hash = (hash ^ byte) * kHashStep;
    }
}

/** Folds in every field of a pipeline. */
void put_pipeline(uint64_t &out, const MoTechGpuPipeline &p) {
    put(out, p.space), put(out, p.one);
    put(out, p.blend.enabled), put(out, p.blend.equation), put(out, p.blend.source);
    put(out, p.blend.destination), put(out, p.blend.constant), put(out, p.blend.source_scale);
    put(out, p.alpha_test), put(out, p.alpha_compare), put(out, p.alpha_reference);
    put(out, p.force_alpha), put(out, p.depth_test), put(out, p.depth_compare);
    put(out, p.depth_write), put(out, p.color_mask);
    put(out, p.scissor.x), put(out, p.scissor.y), put(out, p.scissor.width);
    put(out, p.scissor.height), put(out, p.fog), put(out, p.fog_color), put(out, p.textured);
    const MoTechGpuSampler &s = p.sampler;
    put(out, s.texture), put(out, s.linear), put(out, s.mip_linear), put(out, s.wrap_u);
    put(out, s.wrap_v), put(out, s.function), put(out, s.alpha_from_texture);
    put(out, s.min_u), put(out, s.max_u), put(out, s.min_v), put(out, s.max_v);
    put(out, s.lod_bias), put(out, s.uv_scale);
}

/** Folds into a hash everything the device was told, byte for byte, without the addresses. */
uint64_t stream_of(const test::FakeGpu &device, uint64_t out) {
    for (const test::RecordedCommand &c : device.commands()) {
        put(out, c.kind);
        switch (c.kind) {
        case MOTECH_GPU_CREATE_TARGET:
        case MOTECH_GPU_RESIZE_TARGET:
        case MOTECH_GPU_DESTROY_TARGET:
            put(out, c.as.target);
            break;
        case MOTECH_GPU_CREATE_TEXTURE:
        case MOTECH_GPU_DESTROY_TEXTURE:
            put(out, c.as.texture);
            break;
        case MOTECH_GPU_COPY_TARGET:
            put(out, c.as.copy);
            break;
        case MOTECH_GPU_PASS:
            put(out, c.as.pass.color), put(out, c.as.pass.depth);
            put(out, c.as.pass.clears_color), put(out, c.as.pass.clear_color);
            put(out, c.as.pass.clears_depth), put(out, c.as.pass.clear_depth);
            break;
        case MOTECH_GPU_UPLOAD_TEXTURE:
        case MOTECH_GPU_UPLOAD_TARGET:
            put(out, c.as.upload.name), put(out, c.as.upload.level), put(out, c.as.upload.rect);
            put(out, c.as.upload.grid_width), put(out, c.as.upload.grid_height);
            break;
        default:
            break;
        }
        for (const uint32_t pixel : c.pixels) {
            put(out, pixel);
        }
        for (const test::RecordedDraw &d : c.draws) {
            put(out, d.target);
            put_pipeline(out, d.pipeline);
            for (const MoTechGpuVertex &v : d.vertices) {
                put(out, v);
            }
        }
    }
    return out;
}

/** What a steady field draws with, made once. */
struct Scene {
    GsTarget main, side, other; /**< Other is the buffer of the second field of a world. */
    GsTexture texture;
    uint64_t quads = 0, mesh = 0;
    uint64_t turning = 0, world = 0, still = 0; /**< A mesh that knows its tick and the marks. */
    int width = 0, height = 0;
    std::vector<uint32_t> upload = std::vector<uint32_t>(size_t(16) * 16, 0xFF336699u);
};

Scene make_scene(int width, int height) {
    Scene scene;
    scene.width = width;
    scene.height = height;
    scene.main = make_target(width, height, 64, uint32_t((width + 63) / 64));
    scene.side = make_target(64, 64, 0, 1);
    const std::vector<uint32_t> red(size_t(16) * 16, 0xFF0000FFu);
    const TextureHandle handle = register_texture(16, 16, red);
    scene.texture = texture_of(handle, 16, 16);
    MaterialDef material;
    material.texture = handle;
    material.blend = Blend::Alpha;
    const MaterialHandle made = register_material(material);
    const Quad quad{4, 4, 32, 32, 0, 0, 16, 16};
    scene.quads = submit_quads({&quad, 1}, made, 640, 448);
    const Vertex corners[] = {{-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f}, {0.0f, 0.5f, 0.5f}};
    MeshDraw mesh;
    mesh.mesh = register_mesh(corners);
    mesh.material = made;
    mesh.cull = Cull::None;
    scene.mesh = submit_mesh(mesh);
    CHECK(scene.quads != 0 && scene.mesh != 0);
    scene.other = make_target(width, height, 0x3800, scene.main.fbw);
    sys::TickView seen{1, {}};
    sys::view_from_pose({{}, motech_quat_identity()}, seen.view);
    mesh.tick_view = seen;
    scene.turning = submit_mesh(mesh);
    // A projection of one to one with its planes at 1 and 100.
    constexpr float kFar = 100.0f, kDepth = kFar / (kFar - 1.0f);
    scene.world = submit_mark(
        WorldMark{seen, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, kDepth, 1, 0, 0, -kDepth, 0}, 1.0f, kFar});
    scene.still = submit_mark({});
    return scene;
}

/** A field of sprites, triangles, lines, points, bright and alpha failing draws, a texture, a
 *  target copy, guest uploads and native draws. */
void draw_field(const Scene &scene) {
    const GsTarget &t = scene.main;
    gs_gpu_draw(sprite(t, 0, 0, float(scene.width), float(scene.height), plain(), 16, 32, 48, 128));
    gs_gpu_draw(sprite(scene.side, 0, 0, 64, 64, plain(), 1, 2, 3, 128));
    GsPixelState blend = plain();
    blend.abe = true;
    blend.ab_a = kCs, blend.ab_b = kCd, blend.ab_c = kAs, blend.ab_d = kCd;
    gs_gpu_draw(sprite(scene.side, 4, 4, 40, 40, blend, 90, 80, 70, 64));
    GsPixelState bright = plain();
    bright.abe = bright.zte = true;
    bright.ztst = 2;
    bright.ab_a = kCs, bright.ab_b = kZero, bright.ab_c = kAs, bright.ab_d = kCd;
    GsPixelState failing = plain();
    failing.ate = true;
    failing.atst = 5;
    failing.aref = 0x40;
    failing.afail = 1;
    const GsPixelState states[] = {plain(), blend, bright, failing};
    for (int i = 0; i < 24; ++i) {
        const float x = float(i * 7 % (scene.width - 24)), y = float(i * 13 % (scene.height - 24));
        const GsPixelState &s = states[i % 4];
        gs_gpu_draw(sprite(t, x, y, x + 16, y + 16, s, 100, 110, 120, 192));
        GsDraw triangle = sprite(t, x, y, x + 20, y + 20, s);
        triangle.kind = GsPrimitive::Triangle;
        triangle.vertex_count = 3;
        triangle.gouraud = true;
        triangle.vertices[2] = vertex(x, y + 20);
        gs_gpu_draw(triangle);
        GsDraw line = sprite(t, x, y, x + 9, y + 3, s);
        line.kind = i % 2 == 0 ? GsPrimitive::Line : GsPrimitive::Point;
        line.vertex_count = i % 2 == 0 ? 2 : 1;
        gs_gpu_draw(line);
    }
    GsDraw textured = sprite(t, 8, 8, 40, 40, plain());
    textured.texture = scene.texture;
    gs_gpu_draw(textured);
    GsDraw read = sprite(t, 48, 8, 112, 72, plain());
    read.texture = texture_of(kNoTexture, 64, 64);
    read.texture.tbp = scene.side.fbp;
    read.texture.tbw = scene.side.fbw;
    gs_gpu_draw(read);
    gs_gpu_vram_written(0, scene.side.fbp, scene.side.fbw, {3, 5, 16, 16}, scene.upload);
    gs_gpu_vram_written(0, t.fbp, t.fbw, {7, 9, 16, 16}, scene.upload);
    gs_gpu_native_draw(scene.quads, t, plain());
    gs_gpu_native_draw(scene.mesh, t, plain());
}

/** A field of a match in a buffer: a clear, a mesh and triangles of the world, a draw into another
 *  target between them, and a HUD at the sides. The passes can be drawn again from a later view. */
void draw_world(const Scene &scene, const GsTarget &t) {
    constexpr int kTriangles = 40, kMarks = 12;
    gs_gpu_draw(sprite(t, 0, 0, float(scene.width), float(scene.height), plain(), 16, 32, 48, 128));
    gs_gpu_native_draw(scene.turning, t, plain());
    gs_gpu_native_draw(scene.world, t, plain());
    GsPixelState tested = plain();
    tested.zte = true;
    tested.ztst = 2;
    for (int i = 0; i < kTriangles; ++i) {
        if (i == kTriangles / 2) {
            gs_gpu_draw(sprite(scene.side, 4, 4, 40, 40, plain(), 90, 80, 70, 64));
        }
        const float x = float(i * 7 % (scene.width - 24)), y = float(i * 13 % (scene.height - 24));
        GsDraw triangle = sprite(t, x, y, x + 20, y + 20, tested);
        triangle.kind = GsPrimitive::Triangle;
        triangle.vertex_count = 3;
        triangle.vertices[2] = vertex(x, y + 20);
        for (uint32_t v = 0; v < 3; ++v) {
            triangle.vertices[v].z = 30000 + v * 500;
        }
        gs_gpu_draw(triangle);
    }
    gs_gpu_native_draw(scene.still, t, plain());
    for (int i = 0; i < kMarks; ++i) {
        const float x = float(i % 2 == 0 ? 8 : scene.width - 24), y = float(8 + i * 24);
        GsDraw mark = sprite(t, x, y, x + 16, y + 16, plain());
        mark.texture = scene.texture;
        gs_gpu_draw(mark);
    }
}

/** A size, a present rate and a Render Scale the steady fields run at, and whether they show a
 *  world that every present draws again. */
struct Steady {
    int width, height, hz;
    sys::Scale scale;
    bool world = false;
};

/** Shows a field once, a world as a camera that went on sees it. */
void show_steady(const Steady &c, sys::GpuDisplay out) {
    static const LaterView later = [](uint64_t, float (&view)[16]) {
        const MoTechPose pose{{0.25f, 0, 0}, motech_quat_identity()};
        sys::view_from_pose(pose, view);
        return true;
    };
    if (c.world) {
        (void)gs_gpu_redraw(out, later); // the first fields have nothing kept
    }
    sys::gpu_show(g_uncounted, out, {c.width, c.height}, {}, nullptr);
}

/** Records one field, ends it and shows it as often as the present rate asks. */
void play_field(const Scene &scene, const Steady &c, int field, sys::Pacer &pacer) {
    const uint64_t start = uint64_t(field) * sys::kNtscFieldNs;
    const GsTarget &t = c.world && field % 2 != 0 ? scene.other : scene.main;
    if (c.world) {
        draw_world(scene, t);
    } else {
        draw_field(scene);
    }
    sys::GpuDisplay out;
    const GsDisplay display{t.fbp, t.fbw, 0, 0, 0, scene.width, scene.height, true, field & 1};
    CHECK(gs_gpu_present(display, out));
    if (c.hz <= kTickRateHz) {
        if (pacer.due(start, uint32_t(c.hz) * 1000)) {
            show_steady(c, out);
        }
        return;
    }
    uint64_t last = start;
    for (uint64_t next =
             sys::next_extra_present_ns(start, sys::kNtscFieldNs, last, uint32_t(c.hz) * 1000, 0);
         next; next = sys::next_extra_present_ns(start, sys::kNtscFieldNs, last,
                                                 uint32_t(c.hz) * 1000, 0)) {
        last = next;
        show_steady(c, out);
    }
}

/** Once warm, a field takes no heap allocation from the first draw to its last show, and the device
 *  is told the same bytes as in the field of the same parity before. */
void steady_case(const Steady &c) {
    constexpr int kMeasured = 20;
    const int kWarmup = c.world ? 14 : 6; // a kept frame is let go only four fields later
    test::FakeGpu fake;
    fresh(fake);
    gs_gpu_set_scale(c.scale);
    g_uncounted = fake.api();
    g_replay = g_uncounted.replay;
    g_show = g_uncounted.show;
    g_uncounted.replay = uncounted_replay;
    g_uncounted.show = uncounted_show;
    sys::set_gpu_enqueue_hook(serve_uncounted);
    const Scene scene = make_scene(c.width, c.height);
    sys::Pacer pacer;
    uint64_t reference[2] = {};
    uint64_t digest = kHashStart;
    g_allocations = g_allocated_bytes = 0;
    uint64_t redraws = 0;
    for (int field = 0; field < kWarmup + kMeasured; ++field) {
        fake.clear();
        redraws = field == kWarmup ? gs_gpu_counters().redraws : redraws;
        g_counting = field >= kWarmup;
        play_field(scene, c, field, pacer);
        g_counting = false;
        if (field >= kWarmup) {
            // Below the tick rate the shows, and with them the redraws, skip a field now and then.
            const bool even = !c.world || c.hz > kTickRateHz;
            CHECK(!even || stream_of(fake, kHashStart) == reference[field & 1]);
        } else if (field >= kWarmup - 2) {
            CHECK(!fake.commands().empty());
            digest = stream_of(fake, digest);
            reference[field & 1] = stream_of(fake, kHashStart);
        }
    }
    std::printf("steady %s %dx%d at %d Hz: %llu heap allocations of %llu bytes over %d fields, "
                "stream %016llx\n",
                c.world ? "world" : "field", c.width, c.height, c.hz,
                static_cast<unsigned long long>(g_allocations),
                static_cast<unsigned long long>(g_allocated_bytes), kMeasured,
                static_cast<unsigned long long>(digest));
    CHECK(g_allocations == 0);
    CHECK((gs_gpu_counters().redraws > redraws) == c.world);
    g_device = &g_record;
    sys::set_gpu_enqueue_hook(serve);
}

void steady_fields() {
    for (const Steady &c : {Steady{1337, 777, 37, {1, 1}}, Steady{1337, 777, 984, {3, 2}},
                            Steady{419, 1999, 37, {3, 2}}, Steady{419, 1999, 984, {1, 1}}}) {
        steady_case(c);
    }
}

/** A match on a wide picture with a safe zone takes no heap allocation either, though each of its
 *  passes is kept and drawn again and its HUD is placed. */
void steady_world() {
    gs_gpu_set_layout(0.75f, true, 5.0f);
    steady_case({1337, 777, 37, {3, 2}, true});
    steady_case({419, 1999, 984, {1, 1}, true});
    gs_gpu_set_layout(1.0f, true, 0.0f);
}

int test_main(CaseGroup &cases) {
    sys::set_gpu_enqueue_hook(serve);
    g_device = &g_record;
    cases.run("blend_table", blend_table);
    cases.run("compare_tables", compare_tables);
    cases.run("target_sizes", target_sizes);
    cases.run("display_sizes", display_sizes);
    cases.run("scissors_meet", scissors_meet);
    cases.run("clears_and_cache", clears_and_cache);
    cases.run("target_pages", target_pages);
    cases.run("wide_copy", wide_copy);
    cases.run("bright_halves", bright_halves);
    cases.run("bright_report", bright_report);
    cases.run("state_paths", state_paths);
    cases.run("depth_alias", depth_alias);
    cases.run("pending_clear", pending_clear);
    cases.run("calls_and_plans", calls_and_plans);
    // Many fields at many rates and sizes do not fit the budget of a unit test.
    cases.run_heavy("rates", rates);
    cases.run_heavy("coalesced_calls", coalesced_calls);
    cases.run("flat_squeeze_factor", flat_squeeze_factor);
    cases.run("flat_hud_anchors", flat_hud_anchors);
    cases.run("flat_hud_safe_zone", flat_hud_safe_zone);
    cases.run("flat_menu_pillarbox", flat_menu_pillarbox);
    cases.run("flat_scissor_follows", flat_scissor_follows);
    cases.run("flat_weapon_faces_stay", flat_weapon_faces_stay);
    cases.run("flat_lamp_glows_stay", flat_lamp_glows_stay);
    cases.run("flat_menu_flares_follow", flat_menu_flares_follow);
    cases.run("flat_hud_through_flash", flat_hud_through_flash);
    cases.run_heavy("steady_fields", steady_fields);
    cases.run_heavy("steady_world", steady_world);
    g_device = nullptr;
    sys::set_gpu_enqueue_hook(nullptr);
    std::printf("gs gpu bridge ok\n");
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    const int status = test_main(cases);
    return test_finish() != 0 ? 1 : status;
}
