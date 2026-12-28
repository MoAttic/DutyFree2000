// SPDX-License-Identifier: GPL-3.0-or-later
// The options menu and the frame counter as native quads: emission through the registry, one
// distance field font texture, layout parity with what the menu code draws, and GPU overlay
// submission with no CPU framebuffer in the path.
#include "audio_fake.h"
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_native.h"
#include "renderer/r_ui.h"
#include "sys/sys_gpu.h"
#include "sys/sys_overlay.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

using namespace dfs::renderer;
namespace sys = dfs::sys;

namespace {
struct Event {
    char kind; // f fill, g glyph, i icon, m mesh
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
    struct Mesh {
        std::vector<MoTechGpuOverlayVertex> vertices;
        std::vector<uint32_t> indices;
        MoTechGpuOverlayBlend blend;
    };
    std::vector<Mesh> meshes;
    void mesh(std::span<const MoTechGpuOverlayVertex> vertices, std::span<const uint32_t> indices,
              MoTechGpuOverlayBlend blend) override {
        meshes.push_back(
            {{vertices.begin(), vertices.end()}, {indices.begin(), indices.end()}, blend});
    }
};

/** The quads of a composed overlay with their source back in texels. */
std::vector<Quad> flatten(const sys::OverlayFrame &frame) {
    std::vector<Quad> all;
    for (const auto &run : frame.runs) {
        for (const auto &in : run.quads) {
            Quad q;
            q.x = in.x, q.y = in.y, q.width = in.width, q.height = in.height;
            q.src_x = in.u0 * float(run.texture_size.w);
            q.src_y = in.v0 * float(run.texture_size.h);
            q.src_width = (in.u1 - in.u0) * float(run.texture_size.w);
            q.src_height = (in.v1 - in.v0) * float(run.texture_size.h);
            std::copy(in.color, in.color + sys::kColorChannels, q.color);
            all.push_back(q);
        }
    }
    return all;
}

struct Fake : AudioSettings {
    TsOptions value;
    const TsOptions &effective() const override {
        return value;
    }
    std::string request(const TsOptions &next) override {
        value = next;
        return {};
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
    MenuRenderer{recorded}.fps_hud(view, 60, 0.0f);
    // "60 FPS" has five visible glyphs, drawn in an outline of four offsets, a shadow and the face.
    assert(recorded.events.size() == 30);

    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 60, 0.0f);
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
        MenuRenderer{recorded}.fps_hud(view, rates[i], 0.0f);
        NativeQuadSink sink(view);
        MenuRenderer{sink}.fps_hud(view, rates[i], 0.0f);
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
        MenuRenderer{sink}.fps_hud(view, 144, 0.0f);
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
    MenuRenderer{again}.fps_hud({320, 240}, 60, 0.0f);
    const auto e = again.submit();
    assert(!e.empty() && texture_count() == 1 && material(draw(e[0])->material)->texture == 0);
    registry_clear();
}

// The HUD keeps its place and its share of the picture on outputs of any size, and its text has
// sharp edges at every one.
static void hud_scales_with_the_output() {
    for (const sys::Size view : {sys::Size{20000, 10984}, {1337, 777}, {419, 1999}, {640, 480}}) {
        Recorder recorded;
        MenuRenderer{recorded}.fps_hud(view, 37, 0.0f);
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
}

/** The text of the HUD keeps sharp edges on a large output, drawn by the software device. */
static void hud_is_sharp() {
    registry_clear();
    const sys::Size view{1337, 777};
    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 984, 0.0f);
    const sys::OverlayFrame hud = overlay_frame(sink.submit(), view);
    const std::vector<uint32_t> canvas = dfs::test::SoftGpu().show({}, view, {}, &hud);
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

// The main menu lies on the backdrop of the host, so it fills no screen of its own.
static void main_menu_leaves_the_backdrop_to_the_host() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    menu.advance(kOptionsPageSeconds);
    Recorder recorded;
    MenuRenderer{recorded}.draw(menu, menu_layout(menu.boxed(), menu.selected(), 640, 480),
                                MOTECH_PROMPT_KEYBOARD, std::nullopt);
    assert(!recorded.events.empty());
    assert(std::none_of(recorded.events.begin(), recorded.events.end(), [](const auto &event) {
        return event.dest.w == 640.0f && event.dest.h == 480.0f;
    }));
}

static void menu_layout_parity_and_clip() {
    main_menu_leaves_the_backdrop_to_the_host();
    registry_clear();
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    const sys::Size view{640, 480};
    const auto layout = menu_layout(menu.boxed(), menu.selected(), view.w, view.h);
    menu.advance(kOptionsPageSeconds);

    Recorder recorded;
    MenuRenderer{recorded}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
    assert(recorded.events.size() > 20 && recorded.events[0].kind == 'f');
    // The backdrop is the first quad and covers the whole output.
    NativeQuadSink sink(view);
    MenuRenderer{sink}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
    const sys::OverlayFrame frame = sink.compose();
    const auto quads = flatten(frame);
    assert(frame.runs.size() >= 5 && sink.quad_count() == 0);
    check_parity(recorded, quads);
    const MoTechRect panel = recorded.events[0].dest;
    assert(quads[0].x == panel.x && quads[0].width == panel.w && quads[0].height == panel.h);
    // Runs keep the drawn order: the backdrop, then the added focus band, then the title band.
    assert(frame.runs[0].key == 0 && frame.runs[0].indices.empty());
    assert(frame.runs[1].blend == MOTECH_GPU_OVERLAY_BLEND_ADDITIVE);
    assert(frame.runs[1].indices.size() == 12 && frame.runs[1].key == 0);
    assert(frame.runs[2].blend == MOTECH_GPU_OVERLAY_BLEND_SOURCE_OVER);
    assert(frame.runs[2].indices.size() == 6);
    assert(std::any_of(frame.runs.begin(), frame.runs.end(),
                       [](const auto &run) { return run.key != 0; }));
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
    // Triangles are not cut, and the registry cannot draw them.
    const std::array<MoTechGpuOverlayVertex, 3> corners{};
    const std::array<uint32_t, 3> triangle{0, 1, 2};
    bool refused = false;
    try {
        cut.mesh(corners, triangle, MOTECH_GPU_OVERLAY_BLEND_ADDITIVE);
    } catch (const std::logic_error &) {
        refused = true;
    }
    assert(refused);
    cut.clip(nullptr);
    cut.mesh(corners, triangle, MOTECH_GPU_OVERLAY_BLEND_ADDITIVE);
    refused = false;
    try {
        cut.submit();
    } catch (const std::logic_error &) {
        refused = true;
    }
    assert(refused && cut.compose().runs.size() == 1);

    registry_clear();
}

// The focus band is added over the whole screen, gone at both sides and full at the row middle.
static void focus_band_is_added() {
    for (const auto &[w, h] : {std::pair{640, 480}, {3440, 1440}, {1080, 2340}}) {
        Fake settings;
        OptionsMenu menu(settings);
        menu.open(OptionsContext::Pause);
        menu.advance(kOptionsPageSeconds);
        const auto layout = menu_layout(false, 0, w, h);
        Recorder recorded;
        MenuRenderer{recorded}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
        const auto &band = recorded.meshes.front();
        assert(band.blend == MOTECH_GPU_OVERLAY_BLEND_ADDITIVE && band.vertices.size() == 6);
        const auto &left = band.vertices[0], &middle = band.vertices[2], &right = band.vertices[4];
        assert(left.x == 0 && right.x == float(w) && middle.x > 0 && middle.x < float(w));
        assert(left.color[3] == 0 && right.color[3] == 0 && middle.color[3] == 1);
        assert(near(middle.color[0], 0x28 / 255.f) && near(middle.color[2], 0x50 / 255.f));
        // Nine lines high, from one line below the top of its row.
        const auto placed = layout.place(menu.page_rows());
        assert(middle.y == float(placed[0].y + layout.length(menu_line)));
        assert(band.vertices[3].y - middle.y == float(layout.length(9 * menu_line)));
    }
    registry_clear();
}

// A glyph keeps its width to height ratio on every shape of output.
static void text_keeps_its_shape() {
    const auto ratio = [](int w, int h) {
        const auto layout = menu_layout(false, 0, w, h, false);
        Recorder recorded;
        MenuRenderer{recorded}.text(0, 0, layout.view.scale, "H", 0xffffffffu);
        return recorded.events[0].dest.w / recorded.events[0].dest.h;
    };
    const float reference = ratio(1280, 960);
    for (const auto &[w, h] : {std::pair{1920, 1080},
                               {3840, 2160},
                               {3440, 1440},
                               {5120, 1440},
                               {1080, 2340},
                               {1337, 777},
                               {419, 1999}}) {
        assert(std::abs(ratio(w, h) / reference - 1.0f) < 0.02f);
    }
}

// On wide and tall outputs the backdrop covers the screen and the zoombox frame keeps square
// corners of one size in units, so nothing is stretched.
static void menu_never_stretches() {
    for (const auto &[w, h] : {std::pair{20000, 10984}, {1337, 777}, {419, 1999}}) {
        Fake settings;
        OptionsMenu menu(settings);
        menu.open(OptionsContext::Pause);
        menu.advance(kOptionsPageSeconds);
        menu.focus(5);
        menu.step(OptionsKey::Confirm);
        menu.advance(kOptionsBoxSeconds);
        assert(menu.boxed());
        const auto layout = menu_layout(menu.boxed(), menu.selected(), w, h);
        Recorder recorded;
        MenuRenderer{recorded}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
        const MoTechRect backdrop = recorded.events[0].dest;
        assert(backdrop.x == 0 && backdrop.y == 0 && backdrop.w == float(w) &&
               backdrop.h == float(h));
        const float corner = menu_box_edge * layout.view.scale;
        const auto corners =
            std::count_if(recorded.events.begin(), recorded.events.end(), [&](const auto &event) {
                const auto &at = event.dest;
                const bool placed = at.x == std::round(layout.view.clip.x) &&
                                    at.y == std::round(layout.view.clip.y);
                return event.kind == 'f' && placed && std::abs(at.w - corner) <= 1.0f &&
                       std::abs(at.h - corner) <= 1.0f;
            });
        assert(corners == 1);
    }
}

// The blend, the wrap and the triangles of a run reach the device as they are.
static void overlay_carries_meshes() {
    sys::OverlayFrame frame;
    frame.design = {64, 64};
    sys::OverlayRun run;
    run.blend = MOTECH_GPU_OVERLAY_BLEND_ADDITIVE;
    run.repeat = true;
    const MoTechGpuOverlayVertex at{0, 0, 0, 0, {1, 0, 0, 1}};
    run.vertices = {at, {64, 0, 1, 0, {1, 0, 0, 1}}, {0, 64, 0, 1, {1, 0, 0, 1}}};
    run.indices = {0, 1, 2};
    frame.runs.push_back(run);
    dfs::test::FakeGpu fake;
    const sys::GpuCounters before = sys::gpu_counters();
    sys::gpu_show(fake.api(), {}, {64, 64}, {}, &frame);
    const auto &shown = fake.shows()[0];
    assert(shown.runs.size() == 1 && shown.quads[0].empty());
    assert(shown.runs[0].blend == MOTECH_GPU_OVERLAY_BLEND_ADDITIVE && shown.runs[0].repeat == 1);
    assert(shown.vertices[0].size() == 3 && shown.vertices[0][1].x == 64);
    assert(shown.indices[0] == (std::vector<uint32_t>{0, 1, 2}));
    assert(sys::gpu_counters().vertices - before.vertices == 3);
}

static void gpu_overlay_submission() {
    registry_clear();
    const sys::Size view{320, 240};
    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 60, 0.0f);
    const size_t quads = sink.quad_count();
    const auto frame = overlay_frame(sink.submit(), view);
    assert(frame.runs.size() == 1 && frame.runs[0].quads.size() == quads && frame.runs[0].key != 0);
    assert(frame.runs[0].texels == texture(0)->texels.data() && frame.runs[0].linear);
    assert(frame.runs[0].field_spread == float(MOTECH_FONT_SDF_SPREAD));
    assert(frame.runs[0].quads[0].u1 > frame.runs[0].quads[0].u0);

    // The device gets the quads of the frame as they are, with the spread of the field.
    dfs::test::FakeGpu fake;
    sys::gpu_show(fake.api(), {}, {640, 480}, {}, &frame);
    const auto &shown = fake.shows()[0];
    assert(shown.runs.size() == 1 && shown.quads[0].size() == quads);
    assert(shown.runs[0].key == frame.runs[0].key && shown.runs[0].field_spread == 3.f);
    assert(shown.show.design_width == 320 && shown.show.dest.width == 640);
    registry_clear();
}

/** The software device draws the overlay, sharper on the larger output, and leaves the rest
 *  black. */
static void overlay_is_drawn() {
    registry_clear();
    const sys::Size view{320, 240};
    NativeQuadSink sink(view);
    MenuRenderer{sink}.fps_hud(view, 60, 0.0f);
    const auto frame = overlay_frame(sink.submit(), view);
    dfs::test::SoftGpu soft;
    const auto small = soft.show({}, view, {}, &frame);
    const auto large = soft.show({}, {640, 480}, {}, &frame);
    const auto lit = [](const std::vector<uint32_t> &pixels) {
        return std::count_if(pixels.begin(), pixels.end(),
                             [](uint32_t pixel) { return pixel != 0xff000000u; });
    };
    assert(lit(small) > 0 && lit(large) > 3 * lit(small) && large.back() == 0xff000000u);
    registry_clear();
}

static void build_overlay_follows_the_screen() {
    registry_clear();
    Fake settings;
    OptionsMenu menu(settings);
    // Nothing is shown outside gameplay or without the counter, and the registry keeps no draws for
    // it.
    assert(build_overlay(&menu, {false, true, {320, 240}, MOTECH_PROMPT_KEYBOARD, std::nullopt, 0})
               .empty());
    assert(
        build_overlay(nullptr, {true, false, {320, 240}, MOTECH_PROMPT_KEYBOARD, std::nullopt, 0})
            .empty());
    menu.open(OptionsContext::Main);
    const auto shown =
        build_overlay(&menu, {true, true, {640, 480}, MOTECH_PROMPT_KEYBOARD, std::nullopt, 0});
    assert(!shown.empty() && shown.design.w == 640 && shown.design.h == 480);
    // Draws from earlier calls are released, so storage follows what is on screen.
    for (int i = 0; i < 40; ++i)
        build_overlay(&menu, {true, true, {640, 480}, MOTECH_PROMPT_KEYBOARD, std::nullopt, 0});
    assert(draw_count() < 3 * shown.runs.size() + 3);
    // A closed menu is drawn until it has exited, and then no more.
    const OverlayRequest closing{false, true, {640, 480}, MOTECH_PROMPT_KEYBOARD, std::nullopt, 0};
    menu.advance(0.05);
    menu.close();
    menu.advance(0.02);
    assert(!build_overlay(&menu, closing).empty());
    menu.advance(0.05);
    assert(build_overlay(&menu, closing).empty());
    registry_clear();
}

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    cases.run("fps_counter_emits_native_quads", fps_counter_emits_native_quads);
    cases.run("odd_views_and_rates", odd_views_and_rates);
    cases.run("font_registers_once", font_registers_once);
    cases.run("hud_scales_with_the_output", hud_scales_with_the_output);
    cases.run("text_outside_the_font", text_outside_the_font);
    cases.run("menu_layout_parity_and_clip", menu_layout_parity_and_clip);
    cases.run("menu_never_stretches", menu_never_stretches);
    cases.run("focus_band_is_added", focus_band_is_added);
    cases.run("text_keeps_its_shape", text_keeps_its_shape);
    cases.run("overlay_carries_meshes", overlay_carries_meshes);
    cases.run("gpu_overlay_submission", gpu_overlay_submission);
    cases.run("build_overlay_follows_the_screen", build_overlay_follows_the_screen);
    // A canvas of a million pixels does not fit the budget of a unit test.
    cases.run_heavy("hud_is_sharp", hud_is_sharp);
    cases.run_heavy("overlay_is_drawn", overlay_is_drawn);
    std::puts("native_ui_test: passed");
    return test_finish();
}
