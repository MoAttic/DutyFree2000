// SPDX-License-Identifier: GPL-3.0-or-later
// The options menu and the frame counter as native quads: emission through the registry, one
// distance field font texture, layout parity with what the menu code draws, and GPU overlay
// submission with no CPU framebuffer in the path.
#include "dfs_check.h"
#include "renderer/r_native.h"
#include "renderer/r_ui.h"
#include "sys/sys_overlay.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <span>
#include <vector>

using namespace dfs::renderer;
namespace sys = dfs::sys;

namespace {
struct Event {
    char kind; // f fill, g glyph, i icon
    MoTechRect source, dest;
    uint32_t rgba;
    std::optional<MoTechRect> cut;
};

MoTechRect floats(sys::Rect r) {
    return {float(r.x), float(r.y), float(r.w), float(r.h)};
}

// What the menu code asks for, in order, before any registry or GPU is involved.
struct Recorder final : dfs::ui::QuadSink {
    std::vector<Event> events;
    std::optional<MoTechRect> cut;
    bool icons = false;
    bool use_icons(std::span<const uint32_t>, sys::Size) override {
        return icons = true;
    }
    bool icons_ready() const override {
        return icons;
    }
    void clip(const sys::Rect *rect) override {
        cut = rect ? std::optional<MoTechRect>(floats(*rect)) : std::nullopt;
    }
    void fill(sys::Rect rect, uint32_t rgba) override {
        events.push_back({'f', {}, floats(rect), rgba, cut});
    }
    void glyph(const MoTechFontQuad &q, uint32_t rgba) override {
        const MoTechRect source{q.u0 * 256.f, q.v0 * 144.f, (q.u1 - q.u0) * 256.f,
                                (q.v1 - q.v0) * 144.f};
        events.push_back({'g', source, {q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0}, rgba, cut});
    }
    void icon(sys::Rect source, sys::Rect dest) override {
        events.push_back({'i', floats(source), floats(dest), 0xffffffffu, cut});
    }
};

struct Fake : OptionsSettings {
    TsOptions value;
    const TsOptions &effective() const override {
        return value;
    }
    std::string request(const TsOptions &next) override {
        value = next;
        return {};
    }
};

// A GPU stand in that keeps what the painter hands it and never sees a pixel of the frame.
struct FakeGpu final : sys::OverlayDevice {
    std::map<uint64_t, sys::Size> textures;
    int uploads = 0, draws = 0;
    size_t vertices = 0;
    bool refuse = false;
    float spread = -1.f;
    std::vector<sys::OverlayVertex> last;
    bool has(uint64_t key) const override {
        return textures.count(key) != 0;
    }
    bool upload(uint64_t key, sys::Size size, const uint32_t *texels, bool) override {
        if (refuse || !texels)
            return false;
        ++uploads;
        textures[key] = size;
        return true;
    }
    void draw(uint64_t, float field_spread, std::span<const sys::OverlayVertex> v) override {
        ++draws;
        spread = field_spread;
        vertices += v.size();
        last.assign(v.begin(), v.end());
    }
};

std::vector<Quad> flatten(const std::vector<uint64_t> &ids) {
    std::vector<Quad> all;
    for (auto id : ids) {
        const NativeDraw *d = draw(id);
        assert(d);
        all.insert(all.end(), d->quads.begin(), d->quads.end());
    }
    return all;
}

bool near(float a, float b) {
    return std::abs(a - b) <= 0.01f;
}

bool inside(const Quad &q, MoTechRect r) {
    return q.x >= r.x - 0.01f && q.y >= r.y - 0.01f && q.x + q.width <= r.x + r.w + 0.01f &&
           q.y + q.height <= r.y + r.h + 0.01f;
}

// Every request that lands in its cut becomes exactly one quad, in order, at the requested place
// and source.
void check_parity(const Recorder &recorded, const std::vector<Quad> &quads) {
    size_t next = 0;
    for (const auto &e : recorded.events) {
        if (e.dest.w <= 0 || e.dest.h <= 0)
            continue;
        if (e.cut) {
            const float x0 = std::max(e.dest.x, e.cut->x), y0 = std::max(e.dest.y, e.cut->y);
            const float x1 = std::min(e.dest.x + e.dest.w, e.cut->x + e.cut->w);
            const float y1 = std::min(e.dest.y + e.dest.h, e.cut->y + e.cut->h);
            if (x0 >= x1 || y0 >= y1)
                continue;
        }
        assert(next < quads.size());
        const Quad &q = quads[next++];
        if (e.cut)
            assert(inside(q, *e.cut));
        const bool whole = !e.cut || (e.dest.x >= e.cut->x && e.dest.y >= e.cut->y &&
                                      e.dest.x + e.dest.w <= e.cut->x + e.cut->w &&
                                      e.dest.y + e.dest.h <= e.cut->y + e.cut->h);
        if (whole) {
            assert(near(q.x, e.dest.x) && near(q.y, e.dest.y));
            assert(near(q.width, e.dest.w) && near(q.height, e.dest.h));
            if (e.kind != 'f') {
                assert(near(q.src_x, e.source.x) && near(q.src_y, e.source.y));
                assert(near(q.src_width, e.source.w) && near(q.src_height, e.source.h));
            }
        }
        if (e.kind == 'f' || e.kind == 'g') {
            assert(q.color[0] == float(e.rgba >> 24) / 255.f &&
                   q.color[3] == float(e.rgba & 255u) / 255.f);
        }
    }
    assert(next == quads.size());
}
} // namespace

static void fps_counter_emits_native_quads() {
    registry_clear();
    const sys::Size view{320, 240};
    Recorder recorded;
    MenuRenderer{recorded}.fps_hud(view, 60);
    // "60 FPS" has five visible glyphs, drawn in an outline of four offsets, a shadow and the face.
    assert(recorded.events.size() == 30);

    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 60);
    assert(sink.quad_count() == 30);
    const auto ids = sink.submit();
    assert(ids.size() == 1 && sink.quad_count() == 0);
    const NativeDraw *d = draw(ids[0]);
    assert(d && d->ref_width == 320.f && d->ref_height == 240.f && d->quads.size() == 30);
    const MaterialDef *def = material(d->material);
    assert(def && def->texture != kNoTexture && def->blend == Blend::Alpha &&
           def->filter == Filter::Linear);
    check_parity(recorded, flatten(ids));

    // The face is the last pass: the first glyph sits in the corner of the safe area, 2.5 percent
    // in.
    const Quad &face = d->quads[25];
    MoTechFontGlyph six{};
    assert(motech_font_glyph('6', &six) == MOTECH_OK);
    // The quad reaches past the ink by the spread of the distance field, at the scale of the text.
    const float spread = float(MOTECH_FONT_SDF_SPREAD) * face.width / float(six.w);
    assert(face.x + spread >= 8.f && face.x + spread < 12.f);
    assert(face.y + spread >= 6.f && face.y + spread < 12.f);
    assert(near(face.src_x, six.x) && near(face.src_width, six.w));
    registry_clear();
}

// A counter at an arbitrary rate on a view of arbitrary size emits the same quads the recorder
// sees, and the draw keeps its reference size, with no table of sizes or rates.
static void odd_views_and_rates() {
    registry_clear();
    const sys::Size views[3] = {{20000, 10984}, {1337, 777}, {419, 1999}};
    const int rates[3] = {984, 37, 984};
    for (int i = 0; i < 3; ++i) {
        const sys::Size view = views[i];
        Recorder recorded;
        MenuRenderer{recorded}.fps_hud(view, rates[i]);
        NativeQuadSink sink(view);
        MenuRenderer{sink}.fps_hud(view, rates[i]);
        assert(sink.quad_count() == recorded.events.size());
        const auto ids = sink.submit();
        if (recorded.events.empty()) {
            assert(ids.empty());
            continue;
        }
        assert(ids.size() == 1);
        const NativeDraw *d = draw(ids[0]);
        assert(d && d->ref_width == float(view.w) && d->ref_height == float(view.h) &&
               d->quads.size() == recorded.events.size());
        check_parity(recorded, flatten(ids));
        registry_clear();
    }
    registry_clear();
}

static void font_registers_once() {
    registry_clear();
    std::vector<uint64_t> ids;
    for (const sys::Size view : {sys::Size{320, 240}, {640, 480}, {419, 1999}}) {
        NativeQuadSink sink(view);
        MenuRenderer{sink}.fps_hud(view, 144);
        const auto drawn = sink.submit();
        ids.insert(ids.end(), drawn.begin(), drawn.end());
    }
    // One atlas serves every size, and it is the distance field of MoTech.
    assert(ids.size() == 3 && texture_count() == 1 && material_count() == 1);
    const Texture *atlas = texture(0);
    assert(atlas->width == MOTECH_FONT_ATLAS_W && atlas->height == MOTECH_FONT_ATLAS_H);
    for (size_t i = 0; i < atlas->texels.size(); i += 97)
        assert(atlas->texels[i] >> 24 == motech_font_atlas()[i]);
    // After a clear no handle from before is kept alive by the cache.
    registry_clear();
    NativeQuadSink again({320, 240});
    MenuRenderer{again}.fps_hud({320, 240}, 60);
    const auto e = again.submit();
    assert(!e.empty() && texture_count() == 1 && material(draw(e[0])->material)->texture == 0);
    registry_clear();
}

// The HUD keeps its place and its share of the picture on outputs of any size, and its text has
// sharp edges at every one.
static void hud_scales_with_the_output() {
    for (const sys::Size view : {sys::Size{20000, 10984}, {1337, 777}, {419, 1999}, {640, 480}}) {
        Recorder recorded;
        MenuRenderer{recorded}.fps_hud(view, 37);
        const float unit = float(std::min(view.w, view.h));
        const MoTechRect safe{view.w * 0.025f - unit / 100, view.h * 0.025f - unit / 100,
                              view.w * 0.95f + unit / 50, view.h * 0.95f + unit / 50};
        float tallest = 0;
        for (const auto &e : recorded.events) {
            assert(e.dest.x >= safe.x && e.dest.y >= safe.y);
            assert(e.dest.x + e.dest.w <= safe.x + safe.w &&
                   e.dest.y + e.dest.h <= safe.y + safe.h);
            tallest = std::max(tallest, e.dest.h);
        }
        assert(tallest > unit / 50 && tallest < unit / 14);
    }
    registry_clear();
    const sys::Size view{1337, 777};
    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 984);
    std::vector<uint32_t> canvas(size_t(view.w) * size_t(view.h), 0xff000000u);
    assert(composite_soft(overlay_frame(sink.submit(), view), canvas.data(), view) > 0);
    const auto ink = std::count(canvas.begin(), canvas.end(), 0xffd8f0f4u);
    const auto black = std::count(canvas.begin(), canvas.end(), 0xff000000u);
    const auto edge = std::ptrdiff_t(canvas.size()) - ink - black;
    assert(ink > 200 && edge > 0 && edge < 2 * ink);
    registry_clear();
}

// A name from a device can hold any bytes. Each character the font lacks shows as one mark.
static void text_outside_the_font() {
    Recorder marks, odd;
    MenuRenderer{marks}.text(0, 0, 1, "a??", 0xffffffffu);
    MenuRenderer{odd}.text(0, 0, 1, "a\xc2\xae\t", 0xffffffffu);
    assert(marks.events.size() == 3 && odd.events.size() == 3);
    MenuRenderer empty{odd};
    empty.text(0, 0, 1, "", 0xffffffffu);
    assert(odd.events.size() == 3 && empty.measure_text(1, "") == 0);
    assert(empty.measure_text(2, "Wide") > empty.measure_text(1, "Wide"));
}

static void menu_layout_parity_and_clip() {
    registry_clear();
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    const sys::Size view{640, 480};
    const auto layout =
        menu_layout(menu.page(), menu.style().full_screen, menu.selected(), view.w, view.h);

    Recorder recorded;
    MenuRenderer{recorded}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
    assert(recorded.events.size() > 20 && recorded.events[0].kind == 'f');
    // The panel is the first quad at the layout clip, in the panel color.
    NativeQuadSink sink(view);
    MenuRenderer{sink}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
    const auto ids = sink.submit();
    const auto quads = flatten(ids);
    assert(ids.size() >= 3);
    check_parity(recorded, quads);
    const MoTechRect panel = recorded.events[0].dest;
    assert(quads[0].x == panel.x && quads[0].width == panel.w && quads[0].height == panel.h);
    // Runs alternate between the untextured fill and the font and icon textures, in the drawn
    // order.
    assert(material(draw(ids[0])->material)->texture == kNoTexture);
    bool textured = false;
    for (auto id : ids)
        textured |= material(draw(id)->material)->texture != kNoTexture;
    assert(textured);
    // A glyph cut by the panel edge keeps its texels in place.
    NativeQuadSink cut({100, 100});
    const sys::Rect box{10, 10, 20, 20};
    cut.clip(&box);
    cut.glyph({6, 10, 14, 18, 0, 0, 4 / 256.f, 4 / 144.f}, 0xffffffffu);
    const auto cut_ids = cut.submit();
    const Quad &q = draw(cut_ids[0])->quads[0];
    assert(q.x == 10.f && q.width == 4.f && q.src_x == 2.f && q.src_width == 2.f);
    cut.clip(&box);
    cut.glyph({40, 40, 46, 46, 0, 0, 4 / 256.f, 4 / 144.f}, 0xffffffffu);
    assert(cut.quad_count() == 0);

    registry_clear();
}

static void gpu_overlay_submission() {
    registry_clear();
    const sys::Size view{320, 240};
    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 60);
    const size_t quads = sink.quad_count();
    const auto frame = overlay_frame(sink.submit(), view);
    assert(frame.runs.size() == 1 && frame.runs[0].quads.size() == quads && frame.runs[0].key != 0);
    assert(frame.runs[0].texels == texture(0)->texels.data() && frame.runs[0].linear);
    assert(frame.runs[0].field_spread == float(MOTECH_FONT_SDF_SPREAD));
    assert(frame.runs[0].quads[0].u1 > frame.runs[0].quads[0].u0);

    // The CPU frame is never handed to the painter. Its pixels stay as the game left them.
    const std::vector<uint32_t> cpu_frame(view.w * view.h, 0xff123456u);
    auto cpu_copy = cpu_frame;
    FakeGpu gpu;
    sys::OverlayPainter painter(gpu);
    assert(painter.draw(frame, {0, 0, 640, 480}) == 1);
    assert(gpu.uploads == 1 && gpu.draws == 1 && gpu.vertices == quads * 6 && gpu.spread == 3.f);
    // The design space is placed over the target: a 320 wide quad column lands twice as far on a
    // 640 output.
    const auto &first = frame.runs[0].quads[0];
    assert(gpu.last[0].x == first.x * 2.f && gpu.last[0].y == first.y * 2.f);
    assert(gpu.last[2].x == (first.x + first.width) * 2.f &&
           gpu.last[2].y == (first.y + first.height) * 2.f);
    // The next frames reuse the cached texture and upload nothing.
    for (int i = 0; i < 5; ++i)
        painter.draw(frame, {0, 0, 640, 480});
    assert(gpu.uploads == 1 && gpu.draws == 6);
    // A letterboxed target offsets and scales the same quads.
    painter.draw(frame, {0, 30, 320, 180});
    assert(gpu.last[0].y == 30.f + first.y * 0.75f);
    // A device that lost its context uploads again. One that cannot upload skips the run and draws
    // no pixels.
    FakeGpu fresh;
    sys::OverlayPainter again(fresh);
    again.draw(frame, {0, 0, 320, 240});
    assert(fresh.uploads == 1);
    FakeGpu refusing;
    refusing.refuse = true;
    assert(sys::OverlayPainter(refusing).draw(frame, {0, 0, 320, 240}) == 0 && refusing.draws == 0);
    // An empty frame or target draws nothing.
    assert(sys::OverlayPainter(gpu).draw(sys::OverlayFrame{}, {0, 0, 320, 240}) == 0);
    assert(sys::OverlayPainter(gpu).draw(frame, {0, 0, 0, 0}) == 0);
    assert(cpu_frame == cpu_copy);
    // The software fallback rasterizes the same frame for a host with no GPU. Pixels outside the
    // quads stay put.
    std::vector<uint32_t> soft(view.w * view.h, 0xff123456u);
    assert(composite_soft(frame, soft.data(), view) > 0);
    assert(soft[0] == 0xff123456u && soft != cpu_frame);
    assert(composite_soft(sys::OverlayFrame{}, soft.data(), view) == 0);
    registry_clear();
}

static void build_overlay_follows_the_screen() {
    registry_clear();
    Fake settings;
    OptionsMenu menu(settings);
    // Nothing is shown outside gameplay or without the counter, and the registry keeps no draws for
    // it.
    assert(build_overlay(&menu, {false, true, {320, 240}, MOTECH_PROMPT_KEYBOARD, std::nullopt})
               .empty());
    assert(build_overlay(nullptr, {true, false, {320, 240}, MOTECH_PROMPT_KEYBOARD, std::nullopt})
               .empty());
    menu.open(OptionsContext::Main);
    const auto shown =
        build_overlay(&menu, {true, true, {640, 480}, MOTECH_PROMPT_KEYBOARD, std::nullopt});
    assert(!shown.empty() && shown.design.w == 640 && shown.design.h == 480);
    // Draws from earlier calls are released, so storage follows what is on screen.
    for (int i = 0; i < 40; ++i)
        build_overlay(&menu, {true, true, {640, 480}, MOTECH_PROMPT_KEYBOARD, std::nullopt});
    assert(draw_count() < 3 * shown.runs.size() + 3);
    menu.close();
    registry_clear();
}

static int test_main() {
    fps_counter_emits_native_quads();
    odd_views_and_rates();
    font_registers_once();
    hud_scales_with_the_output();
    text_outside_the_font();
    menu_layout_parity_and_clip();
    gpu_overlay_submission();
    build_overlay_follows_the_screen();
    std::puts("native_ui_test: passed");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
