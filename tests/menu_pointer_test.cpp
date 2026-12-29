// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_fake.h"
#include "client/in_pointer.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "menu_art_fake.h"
#include "ui/options_store.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

struct Harness {
    OptionsStore store;
    OptionsMenu menu{store};
    MenuPointer pointer;
    MenuLayout layout{};

    explicit Harness(const std::filesystem::path &path)
        : store(std::make_shared<dfs::Engine>(path / "user"), fake_audio()) {
        dfs::test::fake_disk().make_folders(path);
        assert(store.load().empty());
        menu.open(OptionsContext::Pause);
        sync();
    }

    void sync() {
        layout = menu_layout(menu.part(), menu.selected(), 800, 600);
        pointer.target(layout, menu.page(), menu.selected(), !menu.open() || menu.capturing());
    }

    // The place on screen of a row of the page.
    PlacedRow placed(size_t index) {
        for (const PlacedRow &row : layout.place(menu.rows())) {
            if (row.row == index) {
                return row;
            }
        }
        assert(false && "the row is not on screen");
        return {};
    }
    // A point on a row, in output pixels.
    MoTechPointerPoint row(size_t index) {
        return {float(layout.x(menu_middle)), float(placed(index).y + 2)};
    }
    // A point on the left or the right half of what turns the value of a row.
    MoTechPointerPoint value(size_t index, bool right) {
        if (menu.rows()[index].level >= 0) {
            const PlacedRow bar = placed(index);
            return {float(layout.x(right ? menu_slider_right - 8 : menu_slider_x + 8)),
                    float(bar.y + bar.height - 4)};
        }
        const float arrow = right ? menu_right_arrow_x : menu_left_arrow(menu.rows()[index]);
        return {float(layout.x(arrow + menu_arrow_width / 2)), row(index).y};
    }
    // A point on the left or the right arrow of a tab.
    MoTechPointerPoint flip(bool right) {
        const float arrow = right ? menu_tab_right_x : menu_tab_left_x;
        return {float(layout.x(arrow + menu_arrow_width / 2)), float(layout.y(menu_tab_line) + 4)};
    }

    void button(PointerButton which, bool down, std::optional<MoTechPointerPoint> point) {
        pointer.button(menu, which, down, point, layout);
        sync();
    }

    void click(PointerButton which, std::optional<MoTechPointerPoint> point) {
        button(which, true, point);
        button(which, false, point);
    }

    void motion(std::optional<MoTechPointerPoint> point) {
        pointer.motion(menu, point, layout);
        sync();
    }

    void wheel(int x, int y, MoTechPointerPoint point) {
        pointer.wheel(menu, x, y, point, layout);
        sync();
    }
};

// The boxes of a number of plain rows, without the Back hint of a page.
static std::vector<MoTechPointerBox> plain_boxes(const MenuLayout &layout, size_t count) {
    auto boxes = layout.boxes(std::vector<OptionsRow>(count));
    if (layout.part == MenuPart::Page) {
        boxes.pop_back();
    }
    return boxes;
}

// The row under a point, or minus one.
static int row_at(const MenuLayout &layout, MoTechPointerPoint point, size_t count) {
    const auto boxes = plain_boxes(layout, count);
    size_t at = 0;
    const int status = motech_pointer_hit(boxes.data(), boxes.size(), point, &at);
    assert(status == MOTECH_OK || status == MOTECH_ERR_NOT_FOUND);
    return status == MOTECH_OK ? int(boxes[at].id >> 1u) : -1;
}

static bool close_to(float a, float b) {
    return std::abs(a - b) <= 1.0f;
}

// One factor turns units into pixels on both axes, on every shape of output.
static void nothing_stretches() {
    for (const auto &[w, h] : {std::pair{1280, 960},
                               {1920, 1080},
                               {3440, 1440},
                               {5120, 1440},
                               {1080, 2340},
                               {1337, 777},
                               {419, 1999},
                               {20000, 10984}}) {
        const auto layout = menu_layout(MenuPart::Page, 0, w, h, false);
        const float scale = std::min(float(w) / 640.0f, float(h) / 480.0f);
        assert(std::abs(layout.view.scale - scale) < 1e-4f);
        assert(close_to(float(layout.x(640) - layout.x(0)), 640 * scale));
        assert(close_to(float(layout.y(224) - layout.y(0)), 480 * scale));
        // The column is centred, 640 units wide, and fills a narrow output.
        assert(close_to(layout.view.clip.w, 640 * scale));
        assert(close_to(layout.view.clip.x * 2 + layout.view.clip.w, float(w)));
        assert(layout.y(layout.help_line + menu_small_lines) <= h + 1);
        assert(layout.y(menu_tab_line) >= 0 && layout.bottom_line < layout.help_line);
    }
    const auto wide = menu_layout(MenuPart::Page, 0, 1920, 1080, false);
    assert(wide.view.clip.x == 240 && wide.view.clip.w == 1440 && wide.help_line == 206);
    // A tall output keeps its help at the bottom safe edge and its tab at the top one.
    const auto phone = menu_layout(MenuPart::Page, 0, 1080, 2340, false);
    const int bottom = phone.y(phone.help_line + menu_small_lines);
    assert(close_to(float(bottom), 2340 * 0.95f));
    assert(close_to(float(phone.y(menu_tab_line)), 2340 * 0.05f));
}

// On touch every row is at least 44 pt high, on a screen of 390 pt on its short side.
static void touch_rows() {
    for (const auto &[w, h] : {std::pair{1080, 2340}, {2340, 1080}}) {
        const auto layout = menu_layout(MenuPart::Page, 0, w, h, true);
        const float least = 44.0f * float(std::min(w, h)) / 390.0f;
        const auto placed = layout.place(std::vector<OptionsRow>(3));
        assert(placed.size() == 3);
        for (const PlacedRow &row : placed) {
            assert(float(row.height) >= least - 1.0f);
        }
        const auto boxed = menu_layout(MenuPart::Box, 0, w, h, true);
        assert(float(boxed.place(std::vector<OptionsRow>(2))[1].height) >= least - 1.0f);
    }
}

static void mapping() {
    const auto layout = menu_layout(MenuPart::Page, 0, 800, 600, false);
    assert(layout.view.scale == 1.25f && layout.x(menu_label_x) == 140);
    const std::vector<OptionsRow> rows(5);
    const auto placed = layout.place(rows);
    assert(placed.size() == 5 && placed[0].y == layout.y(88) && placed[1].y == layout.y(102));
    const MoTechPointerPoint half{80, float(placed[0].y + 2) / 2};
    const auto mapped = layout.map(half, 400, 300);
    assert(mapped && std::abs(mapped->x - 160) < 0.01f && row_at(layout, *mapped, 5) == 0);
    assert(row_at(layout, {160, float(placed[0].y - 2)}, 5) == -1);
    assert(!layout.map({401, 39}, 400, 300) && !layout.map({30, 301}, 400, 300));
    assert(!layout.map({30, 39}, 0, 300));
    // A wide output leaves the sides outside the column.
    const auto wide = menu_layout(MenuPart::Page, 0, 1600, 600, false);
    assert(wide.view.clip.x == 400 && wide.view.clip.w == 800);
    assert(!wide.map({10, 10}, 1600, 600) && wide.map({410, 10}, 1600, 600));
    // A long page scrolls so that one row past the selected one still shows.
    const auto scroll = menu_layout(MenuPart::Page, 20, 800, 600, false);
    const auto shown = scroll.place(std::vector<OptionsRow>(25));
    assert(shown.front().row > 0 && shown.back().row == 21);
    assert(row_at(scroll, {160, float(shown.front().y + 2)}, 25) == int(shown.front().row));
    // A row with a bar is taller.
    std::vector<OptionsRow> bars(3);
    bars[0].level = 50;
    const auto tall = layout.place(bars);
    assert(tall[1].y == layout.y(88 + menu_slider_lines));
    // A closed menu has no output and no rows under the pointer.
    assert(!menu_layout(MenuPart::Page, 0, 0, 0, false).map({0, 0}, 800, 600));
    // Outputs no display has still map and hit the row that is drawn there.
    for (const auto &[w, h] : {std::pair{20000, 10984}, {1337, 777}, {419, 1999}}) {
        const auto odd = menu_layout(MenuPart::Page, 0, w, h, false);
        std::vector<OptionsRow> four(4);
        for (const PlacedRow &row : odd.place(four)) {
            // The window is half the size of its output, as on a dense display.
            const auto at =
                odd.map({float(odd.x(menu_label_x)) / 2, float(row.y + 2) / 2}, w / 2, h / 2);
            assert(at && row_at(odd, *at, 4) == int(row.row));
        }
        four[1].adjustable = true;
        const auto boxes = odd.boxes(four);
        assert(boxes.size() == 6 && boxes[2].kind == MOTECH_POINTER_STEPPER);
        // The left half of the value box holds the left arrow and the right half the right one.
        const float middle = boxes[2].rect.x + boxes[2].rect.w / 2;
        assert(float(odd.x(menu_left_arrow(four[1]) + menu_arrow_width / 2)) < middle);
        assert(float(odd.x(menu_right_arrow_x + menu_arrow_width / 2)) > middle);
    }
}

// The left arrow stands clear of the widest value, so it does not move when the value changes.
static void arrows_stay() {
    OptionsRow row{"Sound", "On"};
    row.widest = "Off";
    const float left = menu_left_arrow(row);
    row.value = "Off";
    assert(menu_left_arrow(row) == left);
    assert(left == menu_value_edge - (3 * (kFakeLetter + kFakeBearing) - 1) - menu_arrow_width);
    // A long value stops clear of the label.
    row.widest = std::string(200, 'W');
    const float label = menu_label_x + 5 * (kFakeLetter + kFakeBearing) - 1;
    assert(menu_left_arrow(row) == menu_value_edge - menu_value_room(row) - menu_arrow_width);
    assert(menu_left_arrow(row) > label);
    // A label of 180 units, the width of Mouse cursor on the disc, leaves 196 for its value.
    row.label = std::string(16, 'M') + " ";
    assert(menu_value_room(row) >= 192.0f);
}

// A zoombox is a compact centred dialog, never the full options panel.
static void box_is_compact() {
    const auto panel = menu_layout(MenuPart::Page, 0, 800, 600, false);
    const auto dialog = menu_layout(MenuPart::Box, 1, 800, 600, false);
    const auto &clip = dialog.view.clip;
    assert(dialog.view.scale == 1.25f && dialog.part == MenuPart::Box);
    assert(clip.x == 190 && clip.w == 420 && std::abs(clip.h - 150.0f) < 0.01f);
    assert(clip.w * clip.h * 4 < panel.view.clip.w * panel.view.clip.h);
    const std::vector<OptionsRow> answers(2);
    const auto placed = dialog.place(answers);
    assert(placed.size() == 2 && plain_boxes(dialog, 2).size() == 2);
    const float x = float(dialog.x(menu_box_width / 2));
    assert(row_at(dialog, {x, float(placed[0].y + 2)}, 2) == 0);
    assert(row_at(dialog, {x, float(placed[1].y + 2)}, 2) == 1);
    assert(row_at(dialog, {x, float(placed[0].y - 2)}, 2) == -1);
    assert(!dialog.map({180, 300}, 800, 600) && !dialog.map({400, 220}, 800, 600));
}

static void dispatch(Harness &h) {
    assert(!h.pointer.visible());
    h.click(PointerButton::Left, h.row(0));
    assert(h.menu.page() == Page::Video);
    h.motion(h.row(1));
    assert(h.pointer.visible() && h.menu.selected() == 1);
    h.motion(std::nullopt);
    h.click(PointerButton::Right, std::nullopt);
    h.button(PointerButton::Left, true, std::nullopt);
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.open() && h.menu.page() == Page::Video && h.menu.selected() == 1);
    h.wheel(0, -1, h.row(1));
    assert(h.menu.selected() == 2);
    h.wheel(0, 1, h.row(1));
    assert(h.menu.selected() == 1);
    // The arrows beside the name flip the tab, once for each click.
    h.click(PointerButton::Left, h.flip(false));
    assert(h.menu.title() == "CHEATS");
    h.click(PointerButton::Left, h.flip(true));
    h.click(PointerButton::Left, h.flip(true));
    assert(h.menu.page() == Page::Sound);
    h.button(PointerButton::Left, true, h.row(1));
    assert(h.menu.page() == Page::Sound);
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.page() == Page::Output);
    // The left half of a bar turns it down on the press, the right half turns it up.
    const auto master = [&] { return h.store.audio().rows()[5].value; };
    h.button(PointerButton::Left, true, h.value(0, false));
    assert(master() == "95");
    h.button(PointerButton::Left, false, h.value(0, false));
    h.click(PointerButton::Left, h.value(0, true));
    assert(master() == "100");
    h.wheel(-1, 0, h.value(0, false));
    assert(master() == "95");
    // The arrows of a value do the same.
    h.click(PointerButton::Left, h.value(3, true));
    assert(h.store.audio().rows()[8].value == "On" && h.menu.selected() == 3);
}

// The Back hint and the right button both leave the page and ask nothing.
static void back(Harness &h, const std::filesystem::path &path) {
    assert(h.menu.page() == Page::Output);
    const MoTechPointerPoint hint{float(h.layout.x(menu_middle)),
                                  float(h.layout.y(menu_hint_line) + 2)};
    h.motion(hint);
    h.click(PointerButton::Left, hint);
    assert(h.menu.page() == Page::Sound && h.menu.selected() == 1);
    h.wheel(0, -1, hint);
    assert(h.menu.selected() == 0);
    h.click(PointerButton::Left, h.row(1));
    h.click(PointerButton::Right, h.row(0));
    assert(h.menu.page() == Page::Sound);
    OptionsStore reopened(std::make_shared<dfs::Engine>(path / "user"), fake_audio());
    assert(reopened.load().empty() && reopened.audio().rows()[5].value == "95");
}

static void gestures(Harness &h) {
    h.motion(h.row(0));
    h.sync();
    // A page that changed under a press takes the press with it.
    h.button(PointerButton::Left, true, h.row(0));
    h.menu.step(OptionsKey::Confirm);
    h.sync();
    h.button(PointerButton::Left, false, h.row(0));
    assert(h.menu.page() == Page::Volume);
    const auto music = [&] { return h.menu.rows()[0].value; };
    assert(music() == "On");

    // So does a move to another row.
    h.button(PointerButton::Left, true, h.row(0));
    h.motion(h.row(1));
    h.button(PointerButton::Left, false, h.row(0));
    assert(music() == "On");

    // A blocked pointer hides and hears nothing.
    h.button(PointerButton::Left, true, h.row(1));
    h.pointer.target(h.layout, h.menu.page(), h.menu.selected(), true);
    assert(!h.pointer.visible());
    h.pointer.motion(h.menu, h.row(1), h.layout);
    h.pointer.button(h.menu, PointerButton::Right, true, h.row(1), h.layout);
    assert(!h.pointer.visible() && h.menu.page() == Page::Volume);
    h.sync();
    h.motion(h.row(0));
    h.button(PointerButton::Left, false, h.row(0));
    assert(music() == "On");

    // A hidden pointer forgets its press and does not click until it moves.
    h.button(PointerButton::Left, true, h.row(0));
    h.pointer.hide();
    assert(!h.pointer.visible());
    h.click(PointerButton::Left, h.row(0));
    assert(music() == "On");
    h.motion(h.row(0));
    h.button(PointerButton::Left, false, h.row(0));
    assert(music() == "On" && h.pointer.visible());

    // The right button steps back once, on its press.
    h.button(PointerButton::Right, true, h.row(1));
    assert(h.menu.page() == Page::Sound);
    h.button(PointerButton::Right, false, h.row(1));
    assert(h.menu.open() && h.menu.page() == Page::Sound);
}

int main() {
    test_begin();
    use_fake_art();
    nothing_stretches();
    touch_rows();
    mapping();
    arrows_stay();
    box_is_compact();
    const std::filesystem::path path = "/pointer-options";
    Harness harness(path);
    dispatch(harness);
    back(harness, path);
    gestures(harness);
    return test_finish();
}
