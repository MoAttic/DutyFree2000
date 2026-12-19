// SPDX-License-Identifier: GPL-3.0-or-later
#include "in_pointer.h"
#include <algorithm>
#include <utility>

bool MenuRect::contains(MenuPoint point) const {
    return point.x >= x && point.x < x + width && point.y >= y && point.y < y + height;
}

PointerPage pointer_page(Page page) {
    switch (page) {
    case Page::Game:
    case Page::General:
    case Page::Hardware:
    case Page::Enhanced:
    case Page::EnhancedVideo:
    case Page::EnhancedInterface:
    case Page::Cheats:
        return PointerPage::Game;
    case Page::Control:
    case Page::Assign:
    case Page::Configure:
    case Page::Gamepad:
    case Page::Mouse:
    case Page::Keyboard:
    case Page::Bindings:
        return PointerPage::Controls;
    default:
        return PointerPage::Options;
    }
}

MenuPoint MenuViewport::drawable(MenuPoint point, int window_width, int window_height) const {
    return {point.x * width / window_width, point.y * height / window_height};
}

std::optional<MenuPoint> MenuViewport::map(MenuPoint point, int window_width,
                                           int window_height) const {
    if (width <= 0 || height <= 0 || window_width <= 0 || window_height <= 0 || zoom <= 0)
        return {};
    if (!normalized.contains({point.x / window_width, point.y / window_height}))
        return {};
    point = drawable(point, window_width, window_height);
    if (!clip.contains(point))
        return {};
    return MenuPoint{(point.x - normalized.x * width) / zoom,
                     (point.y - normalized.y * height) / zoom};
}

MenuLayout menu_layout(Page page, bool full_screen, size_t selected, int width, int height) {
    const int zoom = std::max(1, std::min(width / 340, height / 220));
    if (page == Page::Apply) {
        // APPLY CHANGES? is a compact centred dialog: title, YES and NO rows, then the prompt
        // footer.
        const int line = 11 * zoom;
        const int panel_width = std::min(width, apply_dialog_width * zoom);
        const int panel_height = std::min(height, apply_dialog_height * zoom);
        const int x = (width - panel_width) / 2, y = (height - panel_height) / 2;
        const MenuRect clip{double(x), double(y), double(panel_width), double(panel_height)};
        MenuRect normalized{};
        if (width > 0 && height > 0)
            normalized = {clip.x / width, clip.y / height, clip.width / width,
                          clip.height / height};
        return {{pointer_page(page), normalized, clip, width, height, zoom},
                x,
                x + 12 * zoom,
                y + 29 * zoom,
                line,
                2,
                0};
    }
    const int margin = full_screen ? 0 : 10 * zoom;
    const int panel_width = std::max(0, width - 2 * margin);
    const int panel_height = std::max(0, height - 2 * margin);
    const MenuRect clip{double(margin), double(margin), double(panel_width), double(panel_height)};
    MenuRect normalized{};
    if (width > 0 && height > 0)
        normalized = {clip.x / width, clip.y / height, clip.width / width, clip.height / height};
    const int line = 11 * zoom;
    const int visible = std::max(1, (panel_height - 52 * zoom) / line);
    return {{pointer_page(page), normalized, clip, width, height, zoom},
            margin,
            margin + 12 * zoom,
            margin + 29 * zoom,
            line,
            visible,
            std::max(0, int(selected) - visible + 1)};
}

int MenuLayout::row_at(MenuPoint point, int count) const {
    const int zoom = view.zoom;
    const MenuRect rows{double((left - margin) / zoom - 4),
                        double((top - int(view.clip.y)) / zoom - 2), view.clip.width / zoom - 16,
                        double(visible * line / zoom)};
    if (!rows.contains(point))
        return -1;
    const int row = first + int((point.y - rows.y) / (line / zoom));
    return row < count ? row : -1;
}

int MenuLayout::value_left() const {
    return margin + int(view.clip.width) / 2;
}
int MenuLayout::value_right() const {
    return margin + int(view.clip.width) - 17 * view.zoom;
}

OptionsKey MenuLayout::click_at(MenuPoint point, bool value_row) const {
    if (!value_row)
        return OptionsKey::Confirm;
    const double x = margin + point.x * view.zoom;
    if (x >= value_left() - 2 * view.zoom && x < value_left() + 7 * view.zoom)
        return OptionsKey::Left;
    if (x >= value_left() + 7 * view.zoom)
        return OptionsKey::Right;
    return OptionsKey::Confirm;
}

void MenuPointer::target(const MenuLayout &layout, Page screen, size_t selection, bool blocked) {
    if (view_ == layout.view && screen_ == screen && selection_ == selection && blocked_ == blocked)
        return;
    cancel();
    view_ = layout.view;
    screen_ = screen;
    selection_ = selection;
    blocked_ = blocked;
    if (blocked_)
        visible_ = false;
}

void MenuPointer::cancel() {
    ++epoch_;
    gestures_ = {};
}

void MenuPointer::hide() {
    if (visible_ || gestures_[0] || gestures_[1])
        cancel();
    visible_ = false;
}

void MenuPointer::motion(PointerMenu &menu, std::optional<MenuPoint> point,
                         const MenuLayout &layout) {
    if (blocked_)
        return;
    visible_ = true;
    if (!point)
        return;
    const int row = layout.row_at(*point, int(menu.rows().size()));
    if (row >= 0)
        menu.focus(row);
}

void MenuPointer::button(PointerMenu &menu, PointerButton button, bool down,
                         std::optional<MenuPoint> point, const MenuLayout &layout) {
    auto &held = gestures_[static_cast<size_t>(button)];
    const auto start = std::exchange(held, std::nullopt);
    if (blocked_ || !visible_ || !point)
        return;

    int row = -1;
    OptionsKey key = OptionsKey::Back;
    if (button == PointerButton::Left) {
        const auto rows = menu.rows();
        row = layout.row_at(*point, int(rows.size()));
        if (row < 0 || !rows[row].enabled)
            return;
        key = layout.click_at(*point, rows[row].adjustable);
    }
    if (down) {
        held = Gesture{epoch_, row, key};
    } else if (start && start->epoch == epoch_ && start->row == row && start->key == key) {
        if (row >= 0)
            menu.focus(row);
        menu.step(key);
        cancel();
    }
}

void MenuPointer::wheel(PointerMenu &menu, int x, int y, std::optional<MenuPoint> point,
                        const MenuLayout &layout) {
    if (blocked_ || !point || (!x && !y))
        return;
    const auto rows = menu.rows();
    const int row = layout.row_at(*point, int(rows.size()));
    if (row >= 0 && rows[row].enabled && rows[row].adjustable) {
        menu.focus(row);
        menu.step((x ? x : y) > 0 ? OptionsKey::Right : OptionsKey::Left);
        cancel();
    } else if (y) {
        menu.step(y > 0 ? OptionsKey::Up : OptionsKey::Down);
    }
}
