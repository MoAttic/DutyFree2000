// SPDX-License-Identifier: GPL-3.0-or-later
// The renderer bridge from GS primitives to GPU commands, against recording devices: every row of
// the blend table, the compare tables, target sizes at four scales, display sources at odd sizes,
// the span refusal, the texture cache, target copies, alpha fail passes, clears, aliases, masks,
// and the list per tick under each present rate. No pixel is stored anywhere.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "gpu_recorder.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

using namespace dfs;
using namespace dfs::renderer;
using sys::GpuBlendEquation;
using sys::GpuBlendFactor;
using sys::GpuCommand;
using sys::GpuCompare;

namespace {
/** The device every enqueue serves at once, so a test reads what the device thread would see. */
sys::GpuDevice *g_device = nullptr;
test::RecordingGpu g_record;
void serve() {
    if (g_device) {
        (void)sys::gpu_service(*g_device);
    }
}

/** The GS blend terms and the C factors by their register values. */
constexpr int kCs = 0, kCd = 1, kZero = 2;
constexpr int kAs = 0, kAd = 1, kFix = 2;

/** Says whether the call throws. */
bool throws(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::exception &) {
        return true;
    }
    return false;
}

/** Starts a scene: drops every object and starts the recording over. */
void fresh(sys::GpuDevice &device = g_record) {
    g_device = &g_record;
    gs_gpu_set_scale_percent(sys::kRenderScaleNativePercent);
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

/** Collects the commands of one kind from everything recorded. */
std::vector<GpuCommand> commands_of(GpuCommand::Kind kind) {
    std::vector<GpuCommand> out;
    for (const auto &list : g_record.lists) {
        for (const auto &c : list.commands) {
            if (c.kind == kind) {
                out.push_back(c);
            }
        }
    }
    return out;
}

/** Collects the commands of one kind the fake device replayed. */
std::vector<GpuCommand> commands_of_fake(const test::FakeGpuDevice &fake, GpuCommand::Kind kind) {
    std::vector<GpuCommand> out;
    for (const auto &c : fake.commands()) {
        if (c.kind == kind) {
            out.push_back(c);
        }
    }
    return out;
}

/** Where a blend factor symbol lands for a C term. */
GpuBlendFactor factor(char symbol, int c) {
    const bool inverse = symbol == 'N';
    switch (symbol) {
    case 'Z':
        return GpuBlendFactor::Zero;
    case '1':
        return GpuBlendFactor::One;
    default:
        break;
    }
    if (c == kAs) {
        return inverse ? GpuBlendFactor::OneMinusSourceAlpha : GpuBlendFactor::SourceAlpha;
    }
    if (c == kAd) {
        return inverse ? GpuBlendFactor::OneMinusDestinationAlpha
                       : GpuBlendFactor::DestinationAlpha;
    }
    return inverse ? GpuBlendFactor::OneMinusConstant : GpuBlendFactor::Constant;
}

/** One row of the blend table: A, B, D, the equation and the two factors as symbols, C for the
 *  factor, N for one minus it, 1 for one and Z for zero. */
struct BlendRow {
    int a, b, d;
    GpuBlendEquation equation;
    char source, destination;
};

void blend_table() {
    const BlendRow rows[] = {
        {kCs, kCd, kCd, GpuBlendEquation::Add, 'C', 'N'},
        {kCs, kZero, kCd, GpuBlendEquation::Add, 'C', '1'},
        {kZero, kCd, kCd, GpuBlendEquation::Add, 'Z', 'N'},
        {kCs, kCd, kZero, GpuBlendEquation::Subtract, 'C', 'C'},
        {kCd, kCs, kZero, GpuBlendEquation::ReverseSubtract, 'C', 'C'},
        {kZero, kCs, kCd, GpuBlendEquation::ReverseSubtract, 'C', '1'},
        {kZero, kCd, kCs, GpuBlendEquation::Subtract, '1', 'C'},
        {kCd, kZero, kCs, GpuBlendEquation::Add, '1', 'C'},
        {kCd, kCs, kCs, GpuBlendEquation::Add, 'N', 'C'},
        {kZero, kCs, kCs, GpuBlendEquation::Add, 'N', 'Z'},
        {kCd, kZero, kZero, GpuBlendEquation::Add, 'Z', 'C'},
        {kCs, kZero, kZero, GpuBlendEquation::Add, 'C', 'Z'},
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
        CHECK(gs_blend(same)->destination == GpuBlendFactor::One &&
              gs_blend(same)->source == GpuBlendFactor::Zero);
        same.ab_d = kZero;
        CHECK(gs_blend(same)->source == GpuBlendFactor::Zero &&
              gs_blend(same)->destination == GpuBlendFactor::Zero);
        // A zero minus a color is zero after the clamp.
        for (int b : {kCs, kCd}) {
            GsPixelState zero = plain();
            zero.abe = true;
            zero.ab_c = c;
            zero.ab_a = kZero;
            zero.ab_b = b;
            zero.ab_d = kZero;
            CHECK(gs_blend(zero)->source == GpuBlendFactor::Zero &&
                  gs_blend(zero)->destination == GpuBlendFactor::Zero);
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
    const GpuCompare alpha[] = {
        GpuCompare::Never, GpuCompare::Always,       GpuCompare::Less,    GpuCompare::LessEqual,
        GpuCompare::Equal, GpuCompare::GreaterEqual, GpuCompare::Greater, GpuCompare::NotEqual};
    for (int mode = 0; mode < 8; ++mode) {
        CHECK(gs_alpha_compare(mode) == alpha[mode]);
    }
    CHECK(throws([] { (void)gs_alpha_compare(8); }) && throws([] { (void)gs_alpha_compare(-1); }));
    CHECK(gs_depth_compare(0) == GpuCompare::Never && gs_depth_compare(1) == GpuCompare::Always);
    CHECK(gs_depth_compare(2) == GpuCompare::GreaterEqual &&
          gs_depth_compare(3) == GpuCompare::Greater);
    CHECK(throws([] { (void)gs_depth_compare(4); }));
}

void target_sizes() {
    struct Shape {
        uint32_t fbw;
        int rows;
    };
    for (const Shape shape : {Shape{10, 448}, Shape{21, 777}, Shape{7, 1999}, Shape{1, 1}}) {
        for (int percent : {50, 100, 150, 200}) {
            const sys::Size size = gs_target_size(shape.fbw, shape.rows, percent);
            CHECK(size.w == std::max(int(shape.fbw) * 64 * percent / 100, 1));
            CHECK(size.h == std::max(shape.rows * percent / 100, 1));
        }
    }
    CHECK(gs_target_size(0, 0, 50).w == 1 && gs_target_size(0, 0, 50).h == 1);
    CHECK(throws([] { (void)gs_target_size(10, 448, 0); }));
    // The bridge makes the target at the asked scale, and a change resizes it in place.
    for (int percent : {50, 100, 150, 200}) {
        fresh();
        gs_gpu_set_scale_percent(percent);
        const GsTarget t = make_target();
        gs_gpu_draw(sprite(t, 10, 10, 20, 20, plain()));
        (void)show_field(t, 640, 448);
        const auto created = commands_of(GpuCommand::Kind::CreateTarget);
        CHECK(created.size() == 1 && created[0].with_depth);
        // The target is made as tall as the draw reaches, and the display grows it to its rows.
        CHECK(created[0].size.w == 640 * percent / 100 && created[0].size.h == 20 * percent / 100);
        const auto shown = commands_of(GpuCommand::Kind::ResizeTarget);
        CHECK(shown.size() == 1 && shown[0].size.h == 448 * percent / 100);
        const auto draws = g_record.draws();
        CHECK(draws.size() == 1 && draws[0].pipeline.scissor.w == 640 * percent / 100);
        CHECK(draws[0].vertices.size() == 6 &&
              draws[0].vertices[0].x == 10.0f * float(percent) / 100.0f);
    }
    CHECK(throws([] { gs_gpu_set_scale_percent(49); }) &&
          throws([] { gs_gpu_set_scale_percent(201); }));
    fresh();
    const GsTarget t = make_target();
    gs_gpu_draw(sprite(t, 0, 0, 8, 8, plain()));
    gs_gpu_set_scale_percent(200);
    gs_gpu_draw(sprite(t, 0, 0, 8, 8, plain()));
    (void)show_field(t, 640, 448);
    const auto resized = commands_of(GpuCommand::Kind::ResizeTarget);
    // One resize for the scale, one for the rows the display shows.
    CHECK(resized.size() == 2 && resized[0].size.w == 1280 && resized[1].size.h == 896);
    CHECK(commands_of(GpuCommand::Kind::CreateTarget).size() == 1);
}

/** One display at a size: the target is the width in whole 64 pixel units and the source rectangle
 *  lands at the scale. */
void display_at(uint32_t fbw, int w, int h) {
    test::FakeGpuDevice fake(16384);
    g_device = &g_record;
    gs_gpu_set_scale_percent(sys::kRenderScaleNativePercent);
    registry_clear();
    gs_gpu_reset();
    g_device = &fake;
    for (int percent : {100, 200}) {
        gs_gpu_set_scale_percent(percent);
        sys::GpuDisplay out;
        const GsDisplay display{0, fbw, 0, 0, 0, w, h, false, 0};
        CHECK(gs_gpu_present(display, out));
        CHECK(out.source.x == 0 && out.source.y == 0);
        CHECK(out.source.w == w * percent / 100 && out.source.h == h * percent / 100);
        CHECK(out.source.w == display_source(display, percent).w);
        const sys::Size size = gs_target_size(fbw, h, percent);
        CHECK(size.w == int(fbw) * 64 * percent / 100 && size.h == h * percent / 100);
        CHECK(out.source.x + out.source.w <= size.w && out.source.y + out.source.h <= size.h);
        if (percent == 100) {
            // The device holds the width in whole 64 pixel units, at the height of the display.
            CHECK(fake.size_of(out.target).w == int(fbw) * 64 && fake.size_of(out.target).h == h);
        }
    }
    const auto resized = commands_of_fake(fake, GpuCommand::Kind::ResizeTarget);
    CHECK(resized.size() == 1 && resized[0].size.w == int(fbw) * 128 && resized[0].size.h == h * 2);
    g_device = &g_record;
    gs_gpu_reset();
}

void display_sizes() {
    display_at(21, 1337, 777);
    display_at(7, 419, 1999);
    // A display wider or taller than the GS address span is refused and records nothing.
    fresh();
    sys::GpuDisplay out;
    const size_t before = g_record.lists.size();
    CHECK(!gs_gpu_present(GsDisplay{0, 63, 0, 0, 0, 4095, 776, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 33, 0, 0, 0, 2049, 448, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 640, 2049, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 0, 448, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 0, 0, 0, 0, 640, 448, false, 0}, out));
    CHECK(!gs_gpu_present(GsDisplay{0, 10, 0, -1, 0, 640, 448, false, 0}, out));
    CHECK(g_record.lists.size() == before);
    // Two fields name each other when the guest draws fields.
    sys::GpuDisplay first, second;
    CHECK(gs_gpu_present(GsDisplay{0, 10, 0, 0, 0, 640, 448, true, 0}, first));
    CHECK(gs_gpu_present(GsDisplay{20, 10, 0, 0, 0, 640, 448, true, 1}, second));
    CHECK(first.other_field == sys::kNoGpuName && second.other_field == first.target);
    CHECK(second.parity == 1 && second.field == first.field + 1 && second.target != first.target);
}

void clears_and_cache() {
    fresh();
    const GsTarget t = make_target();
    GsPixelState s = plain();
    gs_gpu_draw(sprite(t, 0, 0, 640, 448, s, 0x20, 0x40, 0x60, 0x80));
    gs_gpu_draw(sprite(t, 8, 8, 24, 24, s));
    (void)show_field(t, 640, 448);
    const auto passes = commands_of(GpuCommand::Kind::Pass);
    CHECK(passes.size() == 1 && passes[0].pass.clear_color == 0x80604020u);
    CHECK(passes[0].pass.clear_depth && *passes[0].pass.clear_depth == 0.0f);
    CHECK(passes[0].pass.draws.size() == 1);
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
    CHECK(commands_of(GpuCommand::Kind::CreateTexture).size() == 3);
    CHECK(commands_of(GpuCommand::Kind::DestroyTexture).size() == 2);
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
    const auto created = commands_of(GpuCommand::Kind::CreateTexture);
    CHECK(created.size() == 1 && created[0].levels == 2);
    const auto uploads = commands_of(GpuCommand::Kind::UploadTexture);
    CHECK(uploads.size() == 2 && uploads[0].level == 0 && uploads[1].level == 1);
    CHECK(g_record.draws()[0].pipeline.sampler.mip_linear);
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
    const auto copies = commands_of(GpuCommand::Kind::CopyTargetToTexture);
    CHECK(copies.size() == 2 && copies[0].rect.w == 64 && copies[0].rect.h == 64);
    CHECK(commands_of(GpuCommand::Kind::Readback).empty());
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
    const auto uploaded = commands_of(GpuCommand::Kind::UploadTarget);
    CHECK(uploaded.size() == 1 && uploaded[0].texels.size() == 64 && uploaded[0].rect.x == 4);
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
        CHECK(draws[0].pipeline.alpha_test.enabled &&
              draws[0].pipeline.alpha_test.reference == 0.5f);
        CHECK(draws[0].pipeline.alpha_test.compare == GpuCompare::GreaterEqual);
        if (afail == 0) {
            continue;
        }
        CHECK(draws[1].pipeline.alpha_test.compare == GpuCompare::Less);
        CHECK(draws[1].pipeline.depth.write == (afail == 2));
        const auto &mask = draws[1].pipeline.mask;
        CHECK((mask.r || mask.g || mask.b || mask.a) == (afail != 2) && mask.a == (afail == 1));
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
    CHECK(draws.size() == 2 && draws[0].pipeline.depth.test && draws[0].pipeline.depth.write);
    CHECK(draws[0].pipeline.depth.compare == GpuCompare::GreaterEqual);
    CHECK(!draws[0].pipeline.mask.b && draws[0].pipeline.mask.r && draws[0].pipeline.mask.a);
    CHECK(!draws[1].pipeline.depth.write && draws[1].pipeline.mask.b);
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
    CHECK(last.size() == 1 && last[0].pipeline.fog && last[0].pipeline.force_alpha_bit);
    CHECK(last[0].pipeline.fog_color[0] == 0x40 / 128.0f && last[0].pipeline.fog_color[1] == 1.0f);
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
    CHECK(commands_of(GpuCommand::Kind::CreateTarget).size() == 2);
    const auto passes = commands_of(GpuCommand::Kind::Pass);
    CHECK(passes.size() == 3 && !passes[1].pass.clear_color && passes[1].pass.clear_depth);
    CHECK(passes[1].pass.color == passes[0].pass.color &&
          passes[2].pass.color != passes[0].pass.color);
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
    const auto created = commands_of(GpuCommand::Kind::CreateTarget);
    CHECK(created.size() == 1 && created[0].size.h == 16 && gs_gpu_counters().clears == 1);
    CHECK(!gs_gpu_target_covers(0, 0x2000, 10, {64, 64}));
}

/** One list per tick whatever the present rate, and the shows follow the rate. */
void rates() {
    constexpr int kTicks = 60;
    const GsTarget t = make_target();
    for (int hz : {37, 50, 60, 144, 984, 1000}) {
        test::FakeGpuDevice fake(16384);
        fresh(fake);
        sys::Pacer pacer;
        size_t shows = 0;
        for (int tick = 0; tick < kTicks; ++tick) {
            const uint64_t start = uint64_t(tick) * sys::kNtscFieldNs;
            gs_gpu_draw(sprite(t, 1, 1, 9, 9, plain()));
            const sys::GpuDisplay out = show_field(t, 640, 448);
            if (hz > sys::kTickRateHz) {
                uint64_t last = start;
                for (shows += 1; uint64_t next = sys::next_extra_present_ns(
                                     start, sys::kNtscFieldNs, last, hz, 0);
                     ++shows) {
                    last = next;
                    fake.show(out, {0, 0, 640, 448}, {}, nullptr);
                }
            } else if (pacer.due(start, hz)) {
                ++shows;
                fake.show(out, {0, 0, 640, 448}, {}, nullptr);
            }
        }
        const double expected = std::floor(double(hz) * kTicks * double(sys::kNtscFieldNs) / 1e9);
        CHECK(fake.replays() == size_t(kTicks));
        CHECK(std::fabs(double(shows) - expected) <=
              double(kTicks) * (hz > sys::kTickRateHz ? 1 : 0) + 1);
        CHECK(hz > sys::kTickRateHz ? fake.shows().size() >= size_t(kTicks)
                                    : shows <= size_t(kTicks));
    }
}

int test_main() {
    sys::set_gpu_enqueue_hook(serve);
    g_device = &g_record;
    blend_table();
    compare_tables();
    target_sizes();
    display_sizes();
    clears_and_cache();
    target_pages();
    state_paths();
    depth_alias();
    pending_clear();
    rates();
    g_device = nullptr;
    sys::set_gpu_enqueue_hook(nullptr);
    std::printf("gs gpu bridge ok\n");
    return 0;
}
} // namespace

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
