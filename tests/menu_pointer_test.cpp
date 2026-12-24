// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_pointer.h"
#include "ui/options_store.h"
#include <cassert>
#include <cmath>
#include <cstdio>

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

    MenuPoint row(int index) const {
        return {16, 29.0 + (index - layout.first) * 11};
    }

    void button(PointerButton which, bool down, std::optional<MenuPoint> point) {
        pointer.button(menu, which, down, point, layout);
        sync();
    }

    void click(PointerButton which, std::optional<MenuPoint> point) {
        button(which, true, point);
        button(which, false, point);
    }

    void motion(std::optional<MenuPoint> point) {
        pointer.motion(menu, point, layout);
        sync();
    }

    void wheel(int x, int y, MenuPoint point) {
        pointer.wheel(menu, x, y, point, layout);
        sync();
    }
};

static void mapping() {
    const auto layout = menu_layout(Page::Control, false, 0, 800, 600);
    const auto &view = layout.view;
    assert(view.page == PointerPage::Controls && view.zoom == 2);
    assert(pointer_page(Page::Game) == PointerPage::Game);
    assert(pointer_page(Page::Root) == PointerPage::Options);
    const auto mapped = view.map({30, 39}, 400, 300);
    assert(mapped && std::abs(mapped->x - 20) < 0.001 && std::abs(mapped->y - 29) < 0.001);
    assert(layout.row_at(*mapped, 5) == 0);
    assert(layout.row_at({20, 26}, 5) == -1);
    assert(layout.row_at({2, 29}, 5) == -1);
    assert(layout.row_at({20, 29 + 5 * 11}, 5) == -1);
    assert(view.map({10, 10}, 400, 300));
    assert(!view.map({9, 39}, 400, 300));
    assert(!view.map({390, 39}, 400, 300));
    assert(!view.map({30, 290}, 400, 300));
    assert(!view.map({30, 39}, 0, 300));
    auto clipped = view;
    clipped.clip.x = 70;
    clipped.clip.width -= 50;
    assert(!clipped.map({30, 39}, 400, 300));
    const auto inside = clipped.map({40, 39}, 400, 300);
    assert(inside && std::abs(inside->x - 30) < 0.001);
    const auto scroll = menu_layout(Page::Assign, false, 10, 800, 148);
    assert(scroll.first > 0 && scroll.row_at({16, 29}, 11) == scroll.first);
    assert(menu_layout(Page::Root, true, 0, 800, 600).view.map({0, 0}, 800, 600));
}

// APPLY CHANGES? is a compact centred dialog, never the full options panel.
static void apply_dialog() {
    for (const bool full_screen : {false, true}) {
        const auto panel = menu_layout(Page::Sound, full_screen, 0, 800, 600);
        const auto dialog = menu_layout(Page::Apply, full_screen, 1, 800, 600);
        const auto &clip = dialog.view.clip;
        assert(dialog.view.zoom == 2 && dialog.view.page == PointerPage::Options);
        assert(clip == (MenuRect{208, 230, 384, 140}));
        assert(clip.width * clip.height * 4 < panel.view.clip.width * panel.view.clip.height);
        assert(dialog.margin == 208 && dialog.left == 232 && dialog.top == 288);
        assert(dialog.visible == 2 && dialog.first == 0 && dialog.line == panel.line);
        assert(dialog.top - int(clip.y) == panel.top - int(panel.view.clip.y));
        assert(clip.y + clip.height - (dialog.top + dialog.visible * dialog.line) == 38);
        assert(dialog.row_at({16, 29}, 2) == 0 && dialog.row_at({16, 40}, 2) == 1);
        assert(dialog.row_at({16, 51}, 2) == -1 && dialog.row_at({16, 26}, 2) == -1);
        const auto yes = dialog.view.map({240, 300}, 800, 600);
        assert(yes && std::abs(yes->x - 16) < 0.001 && std::abs(yes->y - 35) < 0.001);
        assert(dialog.row_at(*yes, 2) == 0);
        assert(!dialog.view.map({200, 300}, 800, 600) && !dialog.view.map({400, 220}, 800, 600));
        assert(!dialog.view.map({400, 380}, 800, 600) && !dialog.view.map({600, 300}, 800, 600));
    }
    const auto small = menu_layout(Page::Apply, false, 0, 300, 60);
    assert(small.view.zoom == 1 && small.view.clip == (MenuRect{54, 0, 192, 60}));
    assert(small.row_at({16, 40}, 2) == 1);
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
    const MenuPoint left_arrow{double(h.layout.value_left() - h.layout.margin) / h.layout.view.zoom,
                               h.row(0).y};
    h.click(PointerButton::Left, left_arrow);
    assert(h.menu.staged().master == 95 && h.store.effective().master == 100);
    assert(h.menu.rows()[3].label == "Go Back*");
    const MenuPoint right_arrow{
        double(h.layout.value_right() - h.layout.margin) / h.layout.view.zoom, h.row(0).y};
    h.click(PointerButton::Left, right_arrow);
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
    auto epoch = h.pointer.epoch();
    h.sync();
    assert(h.pointer.epoch() == epoch);
    h.button(PointerButton::Left, true, h.row(0));
    h.menu.step(OptionsKey::Confirm);
    h.sync();
    assert(h.pointer.epoch() > epoch);
    h.button(PointerButton::Left, false, h.row(0));
    assert(h.menu.page() == Page::Video);

    h.button(PointerButton::Left, true, h.row(0));
    epoch = h.pointer.epoch();
    h.motion(h.row(1));
    assert(h.pointer.epoch() > epoch);
    h.button(PointerButton::Left, false, h.row(0));
    assert(h.menu.page() == Page::Video);

    h.button(PointerButton::Right, true, h.row(1));
    epoch = h.pointer.epoch();
    h.pointer.target(h.layout, h.menu.page(), h.menu.selected(), true);
    assert(h.pointer.epoch() > epoch && !h.pointer.visible());
    h.pointer.motion(h.menu, h.row(1), h.layout);
    assert(!h.pointer.visible());
    h.sync();
    h.motion(h.row(1));
    h.button(PointerButton::Right, false, h.row(1));
    assert(h.menu.page() == Page::Video);

    h.button(PointerButton::Right, true, h.row(1));
    h.pointer.hide();
    assert(!h.pointer.visible());
    h.click(PointerButton::Left, h.row(1));
    assert(h.menu.page() == Page::Video);
    h.motion(h.row(1));
    h.button(PointerButton::Right, false, h.row(1));
    assert(h.menu.page() == Page::Video && h.pointer.visible());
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
