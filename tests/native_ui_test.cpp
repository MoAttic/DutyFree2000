// SPDX-License-Identifier: GPL-3.0-or-later
// The options menu and the frame counter as native quads: emission through the registry, one
// distance field for every letter, layout parity with what the menu code draws, and GPU overlay
// submission with no CPU framebuffer in the path.
#include "audio_fake.h"
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/soft_gpu.h"
#include "menu_art_fake.h"
#include "renderer/r_native.h"
#include "renderer/r_public.h"
#include "renderer/r_ui.h"
#include "sys/sys_gpu.h"
#include "sys/sys_overlay.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace dfs::renderer;
namespace sys = dfs::sys;

namespace {
struct Event {
    char kind; // f fill, s shape, p picture, i icon
    sys::MenuRect source, dest;
    uint32_t rgba;
    std::optional<sys::MenuRect> cut;
};

sys::MenuRect floats(sys::Rect r) {
    return {float(r.x), float(r.y), float(r.w), float(r.h)};
}

// What the menu code asks for, in order, before any registry or GPU is involved.
struct Recorder final : dfs::ui::QuadSink {
    std::vector<Event> events;
    std::optional<sys::MenuRect> cut;
    bool icons = false;
    bool use_icons(std::span<const uint32_t>, sys::Size) override {
        return icons = true;
    }
    bool icons_ready() const override {
        return icons;
    }
    void clip(const sys::Rect *rect) override {
        cut = rect ? std::optional<sys::MenuRect>(floats(*rect)) : std::nullopt;
    }
    void fill(sys::Rect rect, uint32_t rgba) override {
        events.push_back({'f', {}, floats(rect), rgba, cut});
    }
    void shape(const sys::MenuRect &source, const sys::MenuRect &dest, uint32_t rgba) override {
        events.push_back({'s', source, dest, rgba, cut});
    }
    void picture(const sys::MenuImage &, const sys::MenuRect &source, sys::Rect dest,
                 uint32_t rgba) override {
        events.push_back({'p', source, floats(dest), rgba, cut});
    }
    void icon(sys::Rect source, sys::Rect dest, uint32_t rgba) override {
        events.push_back({'i', floats(source), floats(dest), rgba, cut});
    }
    /** The events of a kind. */
    std::vector<Event> of(char kind) const {
        std::vector<Event> out;
        std::copy_if(events.begin(), events.end(), std::back_inserter(out),
                     [&](const Event &event) { return event.kind == kind; });
        return out;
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

constexpr uint32_t kBand = 0x3838c8ffu, kMarker = 0x00ff00ffu;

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

bool inside(const Quad &q, sys::MenuRect r) {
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
        assert(q.color[0] == float(e.rgba >> 24) / 255.f &&
               q.color[3] == float(e.rgba & 255u) / 255.f);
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

    // The face is the last pass: the first letter sits in the corner of the safe area, 2.5 percent
    // in. Its quad reaches past the ink by the spread of the distance field, at the scale of the
    // text.
    const Quad &face = d->quads[25];
    const float spread = float(kFakeClear) * face.width / float(kFakeWide + 2 * kFakeClear);
    assert(face.x + spread >= 7.f && face.x + spread < 9.f);
    assert(face.y + spread >= 5.f && face.y + spread < 7.f);
    assert(near(face.src_x, 0) && near(face.src_width, float(kFakeWide + 2 * kFakeClear)));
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
    // One field serves every size, and it is the one of the disc.
    assert(ids.size() == 3 && texture_count() == 1 && material_count() == 1);
    assert(texture(0)->texels == sys::menu_art().field.texels);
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
        const sys::MenuRect safe{view.w * 0.025f - unit / 100, view.h * 0.025f - unit / 100,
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

// A name from a device can hold any bytes. An accented letter shows as its base letter, and each
// other character the font lacks as one mark.
static void text_outside_the_font() {
    using sys::MenuFace;
    const auto letters = [](MenuFace face, std::string_view text) {
        std::vector<const sys::MenuLetter *> out;
        for (const auto &placed : sys::menu_letters(face, text))
            out.push_back(placed.letter);
        return out;
    };
    assert(letters(MenuFace::Large, "a\xe2\x82\xac\t") == letters(MenuFace::Large, "a??"));
    assert(letters(MenuFace::Large, "\xc3\x89t\xc3\xa9\xc3\xbf") ==
           letters(MenuFace::Large, "Etey"));
    assert(letters(MenuFace::Large, "\xc3") == letters(MenuFace::Large, "?"));
    // The small fonts keep the percent sign where the dollar sign belongs.
    assert(letters(MenuFace::Small, "%")[0] == &sys::menu_art().fonts[1].letters['$' - 32]);
    assert(letters(MenuFace::Small, "$") == letters(MenuFace::Small, "?"));
    assert(letters(MenuFace::Large, "%")[0] == &sys::menu_art().fonts[2].letters['%' - 32]);
    // The game measures one unit less than its advances.
    assert(sys::menu_text_width(MenuFace::Small, "ab") == 2 * (kFakeLetter + kFakeBearing) - 1);
    assert(sys::menu_text_width(MenuFace::Small, "") == 0);
    // Pairs of letters stand as the kerning table says, and only between two letters.
    auto art = fake_art();
    art.fonts[2].letters['A' - 32].row = 1;
    art.fonts[2].letters['V' - 32].column = 2;
    art.fonts[2].kerning[sys::kKernSide + 2] = -3;
    sys::use_menu_art({[art] { return art; }, {}});
    assert(sys::menu_text_width(MenuFace::Large, "AV") == 2 * (kFakeLetter + kFakeBearing) - 4);
    assert(sys::menu_letters(MenuFace::Large, "AV")[1].x == kFakeLetter + kFakeBearing - 3);
    assert(sys::menu_text_width(MenuFace::Large, "VA") == 2 * (kFakeLetter + kFakeBearing) - 1);
    // Without a source there is no second font.
    sys::use_menu_art({});
    bool refused = false;
    try {
        (void)sys::menu_art();
    } catch (const std::logic_error &) {
        refused = true;
    }
    assert(refused);
    use_fake_art();
}

// The main menu lies on the backdrop of the host, so it fills no screen of its own.
static void main_menu_leaves_the_backdrop_to_the_host() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Main);
    menu.advance(kOptionsPageSeconds);
    Recorder recorded;
    MenuRenderer{recorded}.draw(menu, menu_layout(menu.part(), menu.selected(), 640, 480),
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
    const auto layout = menu_layout(menu.part(), menu.selected(), view.w, view.h);
    menu.advance(kOptionsPageSeconds);

    Recorder recorded;
    MenuRenderer{recorded}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
    assert(recorded.events.size() > 20 && recorded.events[0].kind == 'f');
    // The backdrop is the first quad: the whole match, darkened by half.
    NativeQuadSink sink(view);
    MenuRenderer{sink}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
    const sys::OverlayFrame frame = sink.compose();
    const auto quads = flatten(frame);
    assert(frame.runs.size() >= 2 && sink.quad_count() == 0);
    check_parity(recorded, quads);
    const sys::MenuRect dark = recorded.events[0].dest;
    assert(dark.x == 0 && dark.y == 0 && dark.w == 640 && dark.h == 480);
    assert(recorded.events[0].rgba == 0x00000080u);
    // The only other plain rectangle is the band behind the row in focus: there is no title band.
    assert(recorded.of('f').size() == 2 && recorded.of('f')[1].rgba == kBand);
    assert(std::all_of(frame.runs.begin(), frame.runs.end(), [](const auto &run) {
        return run.indices.empty() && run.blend == MOTECH_GPU_OVERLAY_BLEND_SOURCE_OVER;
    }));
    // A letter cut by an edge keeps its texels in place.
    NativeQuadSink cut({100, 100});
    const sys::Rect box{10, 10, 20, 20};
    cut.clip(&box);
    cut.shape({0, 0, 4, 4}, {6, 10, 8, 8}, 0xffffffffu);
    const auto cut_ids = cut.submit();
    const Quad &q = draw(cut_ids[0])->quads[0];
    assert(q.x == 10.f && q.width == 4.f && q.src_x == 2.f && q.src_width == 2.f);
    cut.clip(&box);
    cut.shape({0, 0, 4, 4}, {40, 40, 6, 6}, 0xffffffffu);
    assert(cut.quad_count() == 0);
    registry_clear();
}

/** Opens a page of the first tab and draws it once it stands. */
static Recorder drawn_page(OptionsMenu &menu, size_t row, sys::Size size) {
    menu.open(OptionsContext::Pause);
    menu.focus(row);
    menu.step(OptionsKey::Confirm);
    menu.advance(kOptionsPageSeconds);
    Recorder out;
    MenuRenderer{out}.draw(menu, menu_layout(menu.part(), menu.selected(), size.w, size.h),
                           MOTECH_PROMPT_KEYBOARD, std::nullopt);
    return out;
}

// The places and colors of the pause menu of the game: a green tab between blinking arrows, rows
// in the middle, and on a page the Back hint in place of the arrows.
static void tabs_and_pages_look_like_the_game() {
    const auto count = [](const Recorder &from, uint32_t rgba) {
        const auto shapes = from.of('s');
        return std::count_if(shapes.begin(), shapes.end(),
                             [&](const Event &event) { return event.rgba == rgba; });
    };
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    menu.advance(kOptionsPageSeconds);
    Recorder tab;
    MenuRenderer{tab}.draw(menu, menu_layout(menu.part(), 0, 640, 480), MOTECH_PROMPT_KEYBOARD,
                           std::nullopt);
    // VIDEO has five letters and the row in focus its arrow, and both arrows of the tab are half
    // as bright in the first half of a blink.
    assert(count(tab, 0x00ff00ffu) == 6 && count(tab, 0x00ff0080u) == 2);
    assert(tab.of('i').empty());
    menu.advance(0.6);
    Recorder later;
    MenuRenderer{later}.draw(menu, menu_layout(menu.part(), 0, 640, 480), MOTECH_PROMPT_KEYBOARD,
                             std::nullopt);
    assert(count(later, 0x00ff00ffu) == 8);
    // The name stands in the middle at line 26, and the first row at line 68.
    const auto shapes = tab.of('s');
    const auto face = std::find_if(shapes.begin(), shapes.end(),
                                   [](const Event &event) { return event.rgba == 0x00ff00ffu; });
    const float border = float(kFakeClear) * float(kFakeLetter) / float(kFakeWide);
    assert(std::abs(face->dest.x + border - (320 - 54 / 2.f)) <= 1.f);
    menu.close();
    menu.advance(1.0);
    const Recorder page = drawn_page(menu, 0, {640, 480});
    assert(count(page, 0x00ff00ffu) == 6 && page.of('i').size() == 1);
    // Display has one bar: its edge and its two parts, beside the darkened match and the band.
    assert(page.of('f').size() == 5);
    registry_clear();
}

/** The one band of a drawing, after checking that its arrow follows it, inside it and left of
 *  every other shape of its row. */
static sys::MenuRect marked_row(const Recorder &drawn) {
    const auto at = std::find_if(drawn.events.begin(), drawn.events.end(),
                                 [](const Event &event) { return event.rgba == kBand; });
    assert(at != drawn.events.end() && at->kind == 'f' && std::next(at) != drawn.events.end());
    assert(std::count_if(drawn.events.begin(), drawn.events.end(),
                         [](const Event &event) { return event.rgba == kBand; }) == 1);
    const sys::MenuRect band = at->dest;
    const Event &marker = *std::next(at);
    const float middle = marker.dest.y + marker.dest.h / 2;
    assert(marker.kind == 's' && marker.rgba == kMarker);
    assert(marker.dest.x >= band.x - marker.dest.w / 2 && middle > band.y &&
           middle < band.y + band.h);
    for (auto after = std::next(at, 2); after != drawn.events.end(); ++after) {
        const float y = after->dest.y + after->dest.h / 2;
        if (after->kind == 's' && y > band.y && y < band.y + band.h) {
            assert(after->dest.x + after->dest.w / 2 > marker.dest.x + marker.dest.w / 2);
        }
    }
    return band;
}

static Recorder drawn(OptionsMenu &menu) {
    Recorder out;
    MenuRenderer{out}.draw(menu, menu_layout(menu.part(), menu.selected(), 640, 480),
                           MOTECH_PROMPT_KEYBOARD, std::nullopt);
    return out;
}

// The row in focus has a band and an arrow, whether the pad or the pointer chose it, and the page
// behind a question has neither.
static void focused_row_is_marked() {
    for (const auto context : {OptionsContext::Main, OptionsContext::Pause}) {
        Fake settings;
        OptionsMenu menu(settings);
        menu.open(context);
        menu.advance(kOptionsPageSeconds);
        const sys::MenuRect first = marked_row(drawn(menu));
        menu.step(OptionsKey::Down);
        const sys::MenuRect pad = marked_row(drawn(menu));
        assert(pad.y > first.y && pad.x == first.x && pad.w == first.w);
        menu.focus(2);
        assert(marked_row(drawn(menu)).y > pad.y);
        menu.focus(1);
        menu.step(OptionsKey::Confirm);
        menu.advance(kOptionsPageSeconds);
        const sys::MenuRect page = marked_row(drawn(menu));
        menu.focus(6);
        menu.step(OptionsKey::Confirm);
        menu.advance(kOptionsBoxSeconds);
        assert(menu.boxed());
        const sys::MenuRect answer = marked_row(drawn(menu));
        assert(answer.w < page.w);
    }
    registry_clear();
}

// A locked row in focus keeps its mark, and its gray is light enough to read on the band.
static void locked_row_reads_on_the_band() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    menu.step(OptionsKey::Right);
    menu.step(OptionsKey::Right);
    menu.focus(0);
    menu.step(OptionsKey::Confirm);
    menu.advance(kOptionsPageSeconds);
    assert(!menu.rows()[menu.selected()].enabled);
    const Recorder page = drawn(menu);
    (void)marked_row(page);
    assert(std::any_of(page.events.begin(), page.events.end(),
                       [](const Event &event) { return event.rgba == 0xa8a8a8ffu; }));
    registry_clear();
}

// Reset to PS2 fidelity goes through on a desktop and on a native host with Skip intro on, and
// leaves the choices of the game as they were.
static void reset_passes_the_host_with_skip_intro_on() {
    struct Host : AudioSettings {
        TsOptions value;
        bool native = false;
        const TsOptions &effective() const override {
            return value;
        }
        std::string request(const TsOptions &next) override {
            const std::string error = unavailable_option(next, value, 0, native);
            if (error.empty()) {
                value = next;
            }
            return error;
        }
    };
    for (const bool native : {false, true}) {
        Host host;
        host.native = native;
        TsOptions &saved = host.value;
        saved.skip_intro = saved.enhanced_menus = saved.cheats = saved.unlocks = 1;
        saved.language = saved.msaa = 2;
        saved.diag_audio_stats = 1;
        saved.hud = 1;
        saved.brightness = 50;
        OptionsMenu menu(host);
        menu.open(OptionsContext::Main);
        menu.focus(1);
        menu.step(OptionsKey::Confirm);
        menu.focus(6);
        menu.step(OptionsKey::Confirm);
        menu.focus(1);
        menu.step(OptionsKey::Confirm);
        assert(!menu.boxed() && saved.hud == 0 && saved.brightness == 100);
        assert(saved.skip_intro == 1 && saved.enhanced_menus == 1 && saved.cheats == 1);
        assert(saved.unlocks == 1 && saved.language == 2 && saved.msaa == 2);
        assert(saved.diag_audio_stats == 1);
    }
}

// A letter keeps its width to height ratio on every shape of output.
static void text_keeps_its_shape() {
    const auto ratio = [](int w, int h) {
        const auto layout = menu_layout(MenuPart::Page, 0, w, h, false);
        Recorder recorded;
        MenuRenderer{recorded}.text(sys::MenuFace::Large, {0, 0, layout.view.scale}, "H", ~0u);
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
        assert(std::abs(ratio(w, h) / reference - 1.0f) < 0.001f);
    }
}

// On wide and tall outputs the match is dark to every edge and the frame of a question keeps its
// corners, so nothing is stretched.
static void menu_never_stretches() {
    for (const auto &[w, h] : {std::pair{20000, 10984}, {1337, 777}, {419, 1999}}) {
        Fake settings;
        OptionsMenu menu(settings);
        menu.open(OptionsContext::Pause);
        menu.focus(1);
        menu.step(OptionsKey::Confirm);
        menu.focus(6);
        menu.step(OptionsKey::Confirm);
        menu.advance(kOptionsBoxSeconds);
        assert(menu.boxed());
        const auto layout = menu_layout(menu.part(), menu.selected(), w, h);
        Recorder recorded;
        MenuRenderer{recorded}.draw(menu, layout, MOTECH_PROMPT_KEYBOARD, std::nullopt);
        const sys::MenuRect dark = recorded.events[0].dest;
        assert(dark.x == 0 && dark.y == 0 && dark.w == float(w) && dark.h == float(h));
        // Eight parts of the frame: a corner is eight units by four lines of the disc picture.
        const auto parts = recorded.of('p');
        assert(parts.size() == 8);
        for (const size_t corner : {0, 2, 5, 7}) {
            assert(parts[corner].source.w == 8 && parts[corner].source.h == 8);
            assert(std::abs(parts[corner].dest.w - 8 * layout.view.scale) <= 1.0f);
            assert(std::abs(parts[corner].dest.h - 4 * menu_line * layout.view.scale) <= 1.0f);
        }
    }
    registry_clear();
}

// The cursor has its tip on the pointer, comes from the size next above it on screen and has
// another picture over something to press.
static void cursor_is_drawn() {
    Fake settings;
    OptionsMenu menu(settings);
    menu.open(OptionsContext::Pause);
    menu.advance(kOptionsPageSeconds);
    const auto shown = [&](int w, int h, MoTechPointerPoint at) {
        Recorder out;
        const DrawnCursor cursor{at, sys::menu_cursor(0)};
        MenuRenderer{out}.draw(menu, menu_layout(menu.part(), 0, w, h), MOTECH_PROMPT_KEYBOARD,
                               cursor);
        assert(out.events.back().kind == 'p');
        return out.events.back();
    };
    const Event small = shown(640, 480, {10, 10});
    assert(small.dest.w == 32 && small.dest.x == 8 && small.dest.y == 8);
    assert(small.source.x == 0 && small.source.y == 192 && small.source.w == 32);
    // The first row of the tab stands at line 68.
    const Event over = shown(1280, 960, {640, 2 * 70 * menu_line});
    assert(over.dest.w == 64 && over.source.x == 128 && over.source.y == 128);
    assert(shown(3840, 2160, {1, 1}).source.w == 128);
    assert(sys::menu_cursor(1) == nullptr);
    registry_clear();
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
    assert(frame.runs[0].field_spread == float(kFakeClear));
    assert(frame.runs[0].quads[0].u1 > frame.runs[0].quads[0].u0);

    // The device gets the quads of the frame as they are, with the spread of the field.
    dfs::test::FakeGpu fake;
    sys::gpu_show(fake.api(), {}, {640, 480}, {}, &frame);
    const auto &shown = fake.shows()[0];
    assert(shown.runs.size() == 1 && shown.quads[0].size() == quads);
    assert(shown.runs[0].key == frame.runs[0].key &&
           shown.runs[0].field_spread == float(kFakeClear));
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

/** An open console is drawn over an empty frame, and tells the log how much of it shows. */
static void console_is_drawn() {
    registry_clear();
    MoTechCvarRegistry *cvars = motech_cvar_registry_create();
    MoTechConsole *console = motech_console_create(cvars);
    OverlayRequest request{false, true, {640, 480}, MOTECH_PROMPT_KEYBOARD, std::nullopt, 0};
    request.console = console;
    assert(build_overlay(nullptr, request).empty());
    motech_console_set_open(console, true);
    assert(!build_overlay(nullptr, request).empty());
    const std::string wide(200, 'w');
    for (int i = 0; i < 40; ++i)
        motech_console_print(console, i % 2 == 0 ? wide.c_str() : "one\ntwo three");
    motech_console_input_text(console, wide.c_str());
    build_overlay(nullptr, request);
    // A page moves by the lines on screen, and scrolling stops where the oldest lines fill it.
    motech_console_scroll_pages(console, 1);
    const size_t page = motech_console_scroll_offset(console);
    assert(page > 0 && page < 20);
    motech_console_scroll(console, 1000);
    assert(motech_console_scroll_offset(console) < 40);
    assert(!build_overlay(nullptr, request).empty());
    motech_console_destroy(console);
    motech_cvar_registry_destroy(cvars);
    registry_clear();
}

int main(int argc, char **argv) {
    test_begin();
    use_fake_art();
    CaseGroup cases(argc, argv);
    cases.run("fps_counter_emits_native_quads", fps_counter_emits_native_quads);
    cases.run("odd_views_and_rates", odd_views_and_rates);
    cases.run("font_registers_once", font_registers_once);
    cases.run("hud_scales_with_the_output", hud_scales_with_the_output);
    cases.run("text_outside_the_font", text_outside_the_font);
    cases.run("menu_layout_parity_and_clip", menu_layout_parity_and_clip);
    cases.run("menu_never_stretches", menu_never_stretches);
    cases.run("tabs_and_pages_look_like_the_game", tabs_and_pages_look_like_the_game);
    cases.run("cursor_is_drawn", cursor_is_drawn);
    cases.run("focused_row_is_marked", focused_row_is_marked);
    cases.run("locked_row_reads_on_the_band", locked_row_reads_on_the_band);
    cases.run("reset_passes_the_host_with_skip_intro_on", reset_passes_the_host_with_skip_intro_on);
    cases.run("text_keeps_its_shape", text_keeps_its_shape);
    cases.run("overlay_carries_meshes", overlay_carries_meshes);
    cases.run("gpu_overlay_submission", gpu_overlay_submission);
    cases.run("build_overlay_follows_the_screen", build_overlay_follows_the_screen);
    cases.run("console_is_drawn", console_is_drawn);
    // A canvas of a million pixels does not fit the budget of a unit test.
    cases.run_heavy("hud_is_sharp", hud_is_sharp);
    cases.run_heavy("overlay_is_drawn", overlay_is_drawn);
    std::puts("native_ui_test: passed");
    return test_finish();
}
