// SPDX-License-Identifier: GPL-3.0-or-later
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
        : store(std::make_shared<dfs::Engine>(path / "user")) {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
        assert(store.load().empty());
        menu.open(OptionsContext::Pause);
        sync();
    }

    void sync() {
        layout = menu_layout(menu.page(), menu.style().full_screen, menu.selected(), 800, 600);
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

// The row boxes of a layout with a number of plain rows.
static std::vector<MoTechPointerBox> plain_boxes(const MenuLayout &layout, size_t count) {
    return layout.boxes(std::vector<OptionsRow>(count));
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
    const auto layout = menu_layout(Page::Control, false, 0, 800, 600);
    assert(layout.view.zoom == 2 && layout.left == 44 && layout.top == 78);
    const auto mapped = layout.map({30, 39}, 400, 300);
    assert(mapped && std::abs(mapped->x - 60) < 0.01f && std::abs(mapped->y - 78) < 0.01f);
    assert(row_at(layout, *mapped, 5) == 0);
    assert(row_at(layout, {60, 73}, 5) == -1 && row_at(layout, {60, 74}, 5) == 0);
    assert(row_at(layout, {24, 78}, 5) == -1 && row_at(layout, {60, 184}, 5) == -1);
    assert(layout.map({10, 10}, 400, 300) && !layout.map({9, 39}, 400, 300));
    assert(!layout.map({390, 39}, 400, 300) && !layout.map({30, 290}, 400, 300));
    assert(!layout.map({30, 39}, 0, 300));
    const auto scroll = menu_layout(Page::Assign, false, 10, 800, 148);
    assert(scroll.first > 0 && plain_boxes(scroll, 11).size() == size_t(scroll.visible));
    assert(row_at(scroll, {float(scroll.left), float(scroll.top)}, 11) == scroll.first);
    assert(menu_layout(Page::Root, true, 0, 800, 600).map({0, 0}, 800, 600));
    // Outputs no display has still map and hit the row that is drawn there.
    for (const auto &[w, h] : {std::pair{20000, 10984}, {1337, 777}, {419, 1999}}) {
        const auto odd = menu_layout(Page::Sound, false, 0, w, h);
        for (int row = 0; row < 4; ++row) {
            const float y = float(odd.top + row * odd.line);
            // The window is half the size of its output, as on a dense display.
            const auto at = odd.map({float(odd.left) / 2, y / 2}, w / 2, h / 2);
            assert(at && row_at(odd, *at, 4) == row);
        }
        std::vector<OptionsRow> rows(4);
        rows[1].adjustable = true;
        const auto boxes = odd.boxes(rows);
        assert(boxes.size() == 5 && boxes[2].kind == MOTECH_POINTER_STEPPER);
        const float half = boxes[2].rect.x + boxes[2].rect.w / 2;
        assert(float(odd.value_left()) < half && float(odd.value_right()) > half);
    }
}

// APPLY CHANGES? is a compact centred dialog, never the full options panel.
static void apply_dialog() {
    for (const bool full_screen : {false, true}) {
        const auto panel = menu_layout(Page::Sound, full_screen, 0, 800, 600);
        const auto dialog = menu_layout(Page::Apply, full_screen, 1, 800, 600);
        const auto &clip = dialog.view.clip;
        const auto &whole = panel.view.clip;
        assert(dialog.view.zoom == 2);
        assert(clip.x == 208 && clip.y == 230 && clip.w == 384 && clip.h == 140);
        assert(clip.w * clip.h * 4 < whole.w * whole.h);
        assert(dialog.margin == 208 && dialog.left == 232 && dialog.top == 288);
        assert(dialog.visible == 2 && dialog.first == 0 && dialog.line == panel.line);
        assert(dialog.top - int(clip.y) == panel.top - int(whole.y));
        assert(int(clip.y + clip.h) - (dialog.top + dialog.visible * dialog.line) == 38);
        const auto yes = dialog.map({240, 300}, 800, 600);
        assert(yes && std::abs(yes->x - 240) < 0.01f && std::abs(yes->y - 300) < 0.01f);
        assert(row_at(dialog, *yes, 2) == 0 && row_at(dialog, {240, 310}, 2) == 1);
        assert(row_at(dialog, {240, 328}, 2) == -1 && row_at(dialog, {240, 283}, 2) == -1);
        assert(!dialog.map({200, 300}, 800, 600) && !dialog.map({400, 220}, 800, 600));
        assert(!dialog.map({400, 380}, 800, 600) && !dialog.map({600, 300}, 800, 600));
    }
    const auto small = menu_layout(Page::Apply, false, 0, 300, 60);
    assert(small.view.zoom == 1 && small.view.clip.x == 54 && small.view.clip.y == 0);
    assert(small.view.clip.w == 192 && small.view.clip.h == 60);
    assert(row_at(small, {70, 40}, 2) == 1);
}

static void dispatch(Harness &h) {
    assert(!h.pointer.visible());
    h.click(PointerButton::Left, h.row(0));
    assert(h.menu.page() == Page::Root);
    h.motion(h.row(1));
    assert(h.pointer.visible() && h.menu.selected() == 1);
    h.motion(std::nullopt);
    h.click(PointerButton::Right, std::nullopt);
    h.button(PointerButton::Left, true, std::nullopt);
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.open() && h.menu.page() == Page::Root && h.menu.selected() == 1);
    h.wheel(0, -1, h.row(1));
    assert(h.menu.selected() == 2);
    h.wheel(0, 1, h.row(1));
    assert(h.menu.selected() == 1);
    h.button(PointerButton::Left, true, h.row(1));
    assert(h.menu.page() == Page::Root);
    h.button(PointerButton::Left, false, h.row(1));
    assert(h.menu.page() == Page::Sound);
    // The left half of a value turns it down on the press, the right half turns it up.
    h.button(PointerButton::Left, true, h.value(0, false));
    assert(h.menu.staged().master == 95 && h.store.effective().master == 100);
    h.button(PointerButton::Left, false, h.value(0, false));
    assert(h.menu.staged().master == 95 && h.menu.rows()[3].label == "Go Back*");
    h.click(PointerButton::Left, h.value(0, true));
    assert(h.menu.staged().master == 100 && h.menu.rows()[3].label == "Go Back" && !h.menu.dirty());
    h.wheel(-1, 0, h.row(0));
    assert(h.menu.staged().master == 95 && h.store.effective().master == 100);
    h.wheel(0, -1, h.row(1));
    assert(h.menu.staged().music == 95 && h.menu.selected() == 1);
    h.click(PointerButton::Left, h.row(0));
    assert(h.menu.staged().master == 100 && h.menu.rows()[3].label == "Go Back*");
    assert(h.store.effective() == TsOptions{});
}

static void apply(Harness &h, const std::filesystem::path &path) {
    assert(h.menu.page() == Page::Sound && h.menu.dirty());
    h.click(PointerButton::Right, h.row(0));
    assert(h.menu.page() == Page::Apply && h.menu.rows().size() == 2 && h.menu.selected() == 0);
    assert(h.store.effective() == TsOptions{});
    h.click(PointerButton::Right, h.row(0));
    assert(h.menu.page() == Page::Sound && h.menu.dirty() && h.menu.staged().music == 95);
    h.motion(h.row(3));
    assert(h.menu.selected() == 3 && h.menu.rows()[3].label == "Go Back*");
    h.click(PointerButton::Left, h.row(3));
    assert(h.menu.page() == Page::Apply);
    h.motion(h.row(1));
    assert(h.menu.selected() == 1);
    h.click(PointerButton::Left, h.row(2));
    assert(h.menu.page() == Page::Apply);
    h.wheel(0, 1, h.row(1));
    assert(h.menu.page() == Page::Apply && h.menu.selected() == 0);
    h.click(PointerButton::Left, h.row(1));
    assert(h.menu.page() == Page::Root && h.menu.selected() == 1 && !h.menu.dirty());
    assert(h.store.effective() == TsOptions{});

    h.click(PointerButton::Left, h.row(1));
    assert(h.menu.page() == Page::Sound && h.menu.rows()[1].value == "100");
    h.click(PointerButton::Right, h.row(0));
    assert(h.menu.page() == Page::Root);
    h.click(PointerButton::Left, h.row(1));
    h.click(PointerButton::Left, h.row(3));
    assert(h.menu.page() == Page::Root);

    h.click(PointerButton::Left, h.row(1));
    h.wheel(0, -1, h.row(1));
    assert(h.menu.staged().music == 95 && h.menu.rows()[3].label == "Go Back*");
    h.button(PointerButton::Left, true, h.row(3));
    h.menu.step(OptionsKey::Back);
    h.sync();
    assert(h.menu.page() == Page::Apply);
    h.button(PointerButton::Left, false, h.row(0));
    assert(h.menu.page() == Page::Apply && h.store.effective() == TsOptions{});
    h.click(PointerButton::Left, h.row(0));
    assert(h.menu.page() == Page::Root && h.store.effective().music == 95 && !h.menu.dirty());
    OptionsStore reopened(std::make_shared<dfs::Engine>(path / "user"));
    assert(reopened.load().empty() && reopened.effective().music == 95);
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
    assert(h.menu.page() == Page::Root);
    h.button(PointerButton::Right, false, h.row(1));
    assert(h.menu.open() && h.menu.page() == Page::Root);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    mapping();
    apply_dialog();
    const auto path = std::filesystem::path(argv[1]) / "pointer-options";
    Harness harness(path);
    dispatch(harness);
    apply(harness, path);
    gestures(harness);
    std::puts("menu_pointer_test: passed");
}
