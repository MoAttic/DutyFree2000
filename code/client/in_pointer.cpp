// SPDX-License-Identifier: GPL-3.0-or-later
// Menu geometry and the pointer that drives the options menu.
#include "in_pointer.h"
#include <algorithm>
#include <array>
#include <utility>

namespace {
constexpr int kLineUnits = 11;
constexpr int kMarginUnits = 10;
constexpr int kLeftUnits = 12;
constexpr int kTopUnits = 29;
constexpr int kFooterUnits = 52;
constexpr int kApplyRows = 2;
constexpr int kValueArrowInset = 17;
constexpr int kValueClickLeftUnits = 2;
constexpr int kValueClickRightUnits = 7;
constexpr int kRowHighlightLeft = 4;
constexpr int kRowHighlightTop = 2;
constexpr int kRowRightTrim = 16;

/** The pages the game options screens group together. */
constexpr std::array<Page, 7> kGamePages = {
    Page::Game,          Page::General,           Page::Hardware, Page::Enhanced,
    Page::EnhancedVideo, Page::EnhancedInterface, Page::Cheats};
/** The pages the controls screens group together. */
constexpr std::array<Page, 7> kControlPages = {Page::Control, Page::Assign, Page::Configure,
                                               Page::Gamepad, Page::Mouse,  Page::Keyboard,
                                               Page::Bindings};

/** The panel rectangle as fractions of the output, or empty when the output has no size. */
MenuRect normalize_clip(const MenuRect &clip, int width, int height) {
    if (width <= 0 || height <= 0) {
        return {};
    }
    return {clip.x / width, clip.y / height, clip.width / width, clip.height / height};
}

/** The compact centered APPLY CHANGES? dialog: title, YES and NO rows, then the prompt footer. */
MenuLayout apply_dialog_layout(Page page, int width, int height, int zoom) {
    const int panel_width = std::min(width, apply_dialog_width * zoom);
    const int panel_height = std::min(height, apply_dialog_height * zoom);
    const int x = (width - panel_width) / 2;
    const int y = (height - panel_height) / 2;
    const MenuRect clip{static_cast<double>(x), static_cast<double>(y),
                        static_cast<double>(panel_width), static_cast<double>(panel_height)};
    return {{pointer_page(page), normalize_clip(clip, width, height), clip, width, height, zoom},
            x,
            x + kLeftUnits * zoom,
            y + kTopUnits * zoom,
            kLineUnits * zoom,
            kApplyRows,
            0};
}
} // namespace

bool MenuRect::contains(MenuPoint point) const {
    return point.x >= x && point.x < x + width && point.y >= y && point.y < y + height;
}

PointerPage pointer_page(Page page) {
    if (std::find(kGamePages.begin(), kGamePages.end(), page) != kGamePages.end()) {
        return PointerPage::Game;
    }
    if (std::find(kControlPages.begin(), kControlPages.end(), page) != kControlPages.end()) {
        return PointerPage::Controls;
    }
    return PointerPage::Options;
}

MenuPoint MenuViewport::drawable(MenuPoint point, int window_width, int window_height) const {
    return {point.x * width / window_width, point.y * height / window_height};
}

std::optional<MenuPoint> MenuViewport::map(MenuPoint point, int window_width,
                                           int window_height) const {
    if (width <= 0 || height <= 0 || window_width <= 0 || window_height <= 0 || zoom <= 0) {
        return {};
    }
    if (!normalized.contains({point.x / window_width, point.y / window_height})) {
        return {};
    }
    point = drawable(point, window_width, window_height);
    if (!clip.contains(point)) {
        return {};
    }
    return MenuPoint{(point.x - normalized.x * width) / zoom,
                     (point.y - normalized.y * height) / zoom};
}

MenuLayout menu_layout(Page page, bool full_screen, size_t selected, int width, int height) {
    const int zoom =
        std::max(1, std::min(width / menu_reference_width, height / menu_reference_height));
    if (page == Page::Apply) {
        return apply_dialog_layout(page, width, height, zoom);
    }
    const int margin = full_screen ? 0 : kMarginUnits * zoom;
    const int panel_width = std::max(0, width - 2 * margin);
    const int panel_height = std::max(0, height - 2 * margin);
    const MenuRect clip{static_cast<double>(margin), static_cast<double>(margin),
                        static_cast<double>(panel_width), static_cast<double>(panel_height)};
    const int line = kLineUnits * zoom;
    const int visible = std::max(1, (panel_height - kFooterUnits * zoom) / line);
    return {{pointer_page(page), normalize_clip(clip, width, height), clip, width, height, zoom},
            margin,
            margin + kLeftUnits * zoom,
            margin + kTopUnits * zoom,
            line,
            visible,
            std::max(0, static_cast<int>(selected) - visible + 1)};
}

int MenuLayout::row_at(MenuPoint point, int count) const {
    const int zoom = view.zoom;
    // The row origin and height are whole menu units, so they divide as integers on purpose.
    const int rows_left = (left - margin) / zoom - kRowHighlightLeft;
    const int rows_top = (top - static_cast<int>(view.clip.y)) / zoom - kRowHighlightTop;
    const int rows_height = visible * line / zoom;
    const int row_height = line / zoom;
    const MenuRect rows{static_cast<double>(rows_left), static_cast<double>(rows_top),
                        view.clip.width / zoom - kRowRightTrim, static_cast<double>(rows_height)};
    if (!rows.contains(point)) {
        return -1;
    }
    const int row = first + static_cast<int>((point.y - rows.y) / row_height);
    return row < count ? row : -1;
}

int MenuLayout::value_left() const {
    return margin + static_cast<int>(view.clip.width) / 2;
}

int MenuLayout::value_right() const {
    return margin + static_cast<int>(view.clip.width) - kValueArrowInset * view.zoom;
}

OptionsKey MenuLayout::click_at(MenuPoint point, bool value_row) const {
    if (!value_row) {
        return OptionsKey::Confirm;
    }
    const double x = margin + point.x * view.zoom;
    if (x >= value_left() - kValueClickLeftUnits * view.zoom &&
        x < value_left() + kValueClickRightUnits * view.zoom) {
        return OptionsKey::Left;
    }
    if (x >= value_left() + kValueClickRightUnits * view.zoom) {
        return OptionsKey::Right;
    }
    return OptionsKey::Confirm;
}

void MenuPointer::target(const MenuLayout &layout, Page screen, size_t selection, bool blocked) {
    if (view_ == layout.view && screen_ == screen && selection_ == selection &&
        blocked_ == blocked) {
        return;
    }
    cancel();
    view_ = layout.view;
    screen_ = screen;
    selection_ = selection;
    blocked_ = blocked;
    if (blocked_) {
        visible_ = false;
    }
}

void MenuPointer::cancel() {
    ++epoch_;
    gestures_ = {};
}

void MenuPointer::hide() {
    if (visible_ || gestures_[0] || gestures_[1]) {
        cancel();
    }
    visible_ = false;
}

void MenuPointer::motion(PointerMenu &menu, std::optional<MenuPoint> point,
                         const MenuLayout &layout) {
    if (blocked_) {
        return;
    }
    visible_ = true;
    if (!point) {
        return;
    }
    const int row = layout.row_at(*point, static_cast<int>(menu.rows().size()));
    if (row >= 0) {
        menu.focus(static_cast<size_t>(row));
    }
}

void MenuPointer::button(PointerMenu &menu, PointerButton button, bool down,
                         std::optional<MenuPoint> point, const MenuLayout &layout) {
    auto &held = gestures_[static_cast<size_t>(button)];
    const auto start = std::exchange(held, std::nullopt);
    if (blocked_ || !visible_ || !point) {
        return;
    }

    int row = -1;
    OptionsKey key = OptionsKey::Back;
    if (button == PointerButton::Left) {
        const auto rows = menu.rows();
        row = layout.row_at(*point, static_cast<int>(rows.size()));
        if (row < 0 || !rows[static_cast<size_t>(row)].enabled) {
            return;
        }
        key = layout.click_at(*point, rows[static_cast<size_t>(row)].adjustable);
    }
    if (down) {
        held = Gesture{epoch_, row, key};
    } else if (start && start->epoch == epoch_ && start->row == row && start->key == key) {
        if (row >= 0) {
            menu.focus(static_cast<size_t>(row));
        }
        menu.step(key);
        cancel();
    }
}

void MenuPointer::wheel(PointerMenu &menu, int x, int y, std::optional<MenuPoint> point,
                        const MenuLayout &layout) {
    if (blocked_ || !point || (x == 0 && y == 0)) {
        return;
    }
    const auto rows = menu.rows();
    const int row = layout.row_at(*point, static_cast<int>(rows.size()));
    if (row >= 0 && rows[static_cast<size_t>(row)].enabled &&
        rows[static_cast<size_t>(row)].adjustable) {
        menu.focus(static_cast<size_t>(row));
        menu.step((x != 0 ? x : y) > 0 ? OptionsKey::Right : OptionsKey::Left);
        cancel();
    } else if (y != 0) {
        menu.step(y > 0 ? OptionsKey::Up : OptionsKey::Down);
    }
}
