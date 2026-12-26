// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_fake.h"
#include "client/in_pointer.h"
#include "ui/options_store.h"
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
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
        assert(store.load().empty());
        menu.open(OptionsContext::Pause);
        sync();
    }

    void sync() {
        layout = menu_layout(menu.boxed(), menu.selected(), 800, 600);
        pointer.target(layout, menu.page(), menu.selected(), !menu.open() || menu.capturing());
    }

    // A point on the label of a row, in output pixels.
    MoTechPointerPoint row(int index) const {
        return {float(layout.left + 4), float(layout.top + (index - layout.first) * layout.line)};
    }
    // A point on the left or the right half of the value of a row.
    MoTechPointerPoint value(int index, bool right) const {
        return {float(right ? layout.value_right() : layout.value_left()), row(index).y};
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

// The row boxes of a layout with a number of plain rows, without the Back prompt.
static std::vector<MoTechPointerBox> plain_boxes(const MenuLayout &layout, size_t count) {
    auto boxes = layout.boxes(std::vector<OptionsRow>(count));
    if (layout.back_width > 0) {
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
    return status == MOTECH_OK ? layout.first + int(at) : -1;
}

static void mapping() {
    const auto layout = menu_layout(false, 0, 800, 600);
    assert(layout.view.zoom == 2 && layout.left == 24 && layout.top == 58);
    const auto mapped = layout.map({30, 29}, 400, 300);
    assert(mapped && std::abs(mapped->x - 60) < 0.01f && std::abs(mapped->y - 58) < 0.01f);
    assert(row_at(layout, *mapped, 5) == 0);
    assert(row_at(layout, {60, 53}, 5) == -1 && row_at(layout, {60, 54}, 5) == 0);
    assert(row_at(layout, {12, 58}, 5) == -1 && row_at(layout, {60, 164}, 5) == -1);
    assert(!layout.map({401, 39}, 400, 300) && !layout.map({30, 301}, 400, 300));
    assert(!layout.map({30, 39}, 0, 300));
    // A wide output leaves the sides outside the column.
    const auto wide = menu_layout(false, 0, 1600, 600);
    assert(wide.view.clip.x == 400 && wide.view.clip.w == 800);
    assert(!wide.map({10, 10}, 1600, 600) && wide.map({410, 10}, 1600, 600));
    const auto scroll = menu_layout(false, 10, 800, 148);
    assert(scroll.first > 0 && plain_boxes(scroll, 11).size() == size_t(scroll.visible));
    assert(row_at(scroll, {float(scroll.left), float(scroll.top)}, 11) == scroll.first);
    assert(menu_layout(false, 0, 800, 600).map({0, 0}, 800, 600));
    // Outputs no display has still map and hit the row that is drawn there.
    for (const auto &[w, h] : {std::pair{20000, 10984}, {1337, 777}, {419, 1999}}) {
        const auto odd = menu_layout(false, 0, w, h);
        for (int row = 0; row < 4; ++row) {
            const float y = float(odd.top + row * odd.line);
            // The window is half the size of its output, as on a dense display.
            const auto at = odd.map({float(odd.left) / 2, y / 2}, w / 2, h / 2);
            assert(at && row_at(odd, *at, 4) == row);
        }
        std::vector<OptionsRow> rows(4);
        rows[1].adjustable = true;
        const auto boxes = odd.boxes(rows);
        assert(boxes.size() == 6 && boxes[2].kind == MOTECH_POINTER_STEPPER);
        // The page is a centred column no wider than 4:3 on every shape.
        const auto &clip = odd.view.clip;
        assert(clip.w <= float(h) * 4.0f / 3.0f + 1.0f);
        assert(std::abs(clip.x * 2 + clip.w - float(w)) <= 2.0f);
        const float half = boxes[2].rect.x + boxes[2].rect.w / 2;
        assert(float(odd.value_left()) < half && float(odd.value_right()) > half);
    }
}

// A zoombox is a compact centred dialog, never the full options panel.
static void box_is_compact() {
    const auto panel = menu_layout(false, 0, 800, 600);
    const auto dialog = menu_layout(true, 1, 800, 600);
    const auto &clip = dialog.view.clip;
    assert(dialog.view.zoom == 2);
    assert(clip.x == 208 && clip.y == 230 && clip.w == 384 && clip.h == 140);
    assert(clip.w * clip.h * 4 < panel.view.clip.w * panel.view.clip.h);
    assert(dialog.margin == 208 && dialog.left == 232 && dialog.top == 288);
    assert(dialog.visible == 2 && dialog.first == 0 && dialog.line == panel.line);
    assert(dialog.back_width == 0 && plain_boxes(dialog, 2).size() == 2);
    const auto yes = dialog.map({240, 300}, 800, 600);
    assert(yes && std::abs(yes->x - 240) < 0.01f && std::abs(yes->y - 300) < 0.01f);
    assert(row_at(dialog, *yes, 2) == 0 && row_at(dialog, {240, 310}, 2) == 1);
    assert(row_at(dialog, {240, 328}, 2) == -1 && row_at(dialog, {240, 283}, 2) == -1);
    assert(!dialog.map({200, 300}, 800, 600) && !dialog.map({400, 220}, 800, 600));
    const auto small = menu_layout(true, 0, 300, 60);
    assert(small.view.zoom == 1 && small.view.clip.x == 54 && small.view.clip.y == 0);
    assert(small.view.clip.w == 192 && small.view.clip.h == 60);
    assert(row_at(small, {70, 40}, 2) == 1);
}

static void dispatch(Harness &h) {
    assert(!h.pointer.visible());
    h.click(PointerButton::Left, h.row(0));
    assert(h.menu.title() == "Options");
    h.motion(h.row(1));
    assert(h.pointer.visible() && h.menu.selected() == 1);
    h.motion(std::nullopt);
    h.click(PointerButton::Right, std::nullopt);
    h.button(PointerButton::Left, true, std::nullopt);
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.open() && h.menu.title() == "Options" && h.menu.selected() == 1);
    h.wheel(0, -1, h.row(1));
    assert(h.menu.selected() == 2);
    h.wheel(0, 1, h.row(1));
    assert(h.menu.selected() == 1);
    h.button(PointerButton::Left, true, h.row(1));
    assert(h.menu.title() == "Options");
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.page() == Page::Sound);
    // The left half of a value turns it down on the press, the right half turns it up.
    h.button(PointerButton::Left, true, h.value(5, false));
    assert(h.store.audio().rows()[5].value == "95");
    h.button(PointerButton::Left, false, h.value(5, false));
    h.click(PointerButton::Left, h.value(5, true));
    assert(h.store.audio().rows()[5].value == "100");
    h.wheel(-1, 0, h.row(5));
    assert(h.store.audio().rows()[5].value == "95");
    h.motion(h.row(1));
    h.wheel(-1, 0, h.row(1));
    assert(h.store.audio().rows()[1].value == "95" && h.menu.selected() == 1);
}

// The Back prompt and the right button both leave one level and ask nothing.
static void back(Harness &h, const std::filesystem::path &path) {
    assert(h.menu.page() == Page::Sound);
    const MoTechPointerPoint prompt{float(h.layout.left + 2), float(h.layout.footer + 2)};
    h.motion(prompt);
    h.click(PointerButton::Left, prompt);
    assert(h.menu.title() == "Options" && h.menu.selected() == 1);
    h.wheel(0, -1, prompt);
    assert(h.menu.selected() == 2);
    h.click(PointerButton::Left, h.row(1));
    h.click(PointerButton::Right, h.row(0));
    assert(h.menu.title() == "Options");
    OptionsStore reopened(std::make_shared<dfs::Engine>(path / "user"), fake_audio());
    assert(reopened.load().empty() && reopened.audio().rows()[1].value == "95");
}

static void gestures(Harness &h) {
    h.motion(h.row(0));
    h.sync();
    // A page that changed under a press takes the press with it.
    h.button(PointerButton::Left, true, h.row(0));
    h.menu.step(OptionsKey::Confirm);
    h.sync();
    h.button(PointerButton::Left, false, h.row(0));
    assert(h.menu.page() == Page::Video);

    // So does a move to another row.
    h.button(PointerButton::Left, true, h.row(0));
    h.motion(h.row(1));
    h.button(PointerButton::Left, false, h.row(0));
    assert(h.menu.page() == Page::Video);

    // A blocked pointer hides and hears nothing.
    h.button(PointerButton::Left, true, h.row(1));
    h.pointer.target(h.layout, h.menu.page(), h.menu.selected(), true);
    assert(!h.pointer.visible());
    h.pointer.motion(h.menu, h.row(1), h.layout);
    h.pointer.button(h.menu, PointerButton::Right, true, h.row(1), h.layout);
    assert(!h.pointer.visible() && h.menu.page() == Page::Video);
    h.sync();
    h.motion(h.row(1));
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.page() == Page::Video);

    // A hidden pointer forgets its press and does not click until it moves.
    h.button(PointerButton::Left, true, h.row(1));
    h.pointer.hide();
    assert(!h.pointer.visible());
    h.click(PointerButton::Left, h.row(1));
    assert(h.menu.page() == Page::Video);
    h.motion(h.row(1));
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.page() == Page::Video && h.pointer.visible());

    // The right button steps back once, on its press.
    h.button(PointerButton::Right, true, h.row(1));
    assert(h.menu.title() == "Options");
    h.button(PointerButton::Right, false, h.row(1));
    assert(h.menu.open() && h.menu.title() == "Options");
}

int main(int argc, char **argv) {
    assert(argc == 2);
    mapping();
    box_is_compact();
    const auto path = std::filesystem::path(argv[1]) / "pointer-options";
    Harness harness(path);
    dispatch(harness);
    back(harness, path);
    gestures(harness);
    std::puts("menu_pointer_test: passed");
}
