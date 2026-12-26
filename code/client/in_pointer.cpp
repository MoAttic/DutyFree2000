// SPDX-License-Identifier: GPL-3.0-or-later
// Menu geometry and the pointer that drives the options menu.
#include "in_pointer.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
constexpr int kLineUnits = 11;
constexpr int kMarginUnits = 10;
constexpr int kLeftUnits = 12;
constexpr int kTopUnits = 29;
constexpr int kFooterUnits = 63;
constexpr int kFooterUp = 15;
constexpr int kBackWidth = 48;
constexpr float kColumnAspect = 4.0f / 3.0f;
constexpr int kBoxRows = 2;
constexpr int kValueArrowInset = 17;
constexpr int kValueClickLeftUnits = 2;
constexpr int kRowHighlightLeft = 4;
constexpr int kRowHighlightTop = 2;
constexpr int kRowRightTrim = 16;

/** A box id holds the row in its upper bits and in the lowest bit whether it is the value box. */
constexpr uint32_t row_id(size_t row, bool value) {
    return (static_cast<uint32_t>(row) << 1u) | (value ? 1u : 0u);
}

/** The id of the Back prompt, above every row id. */
constexpr uint32_t kBackId = UINT32_MAX;

/** The row a box id belongs to. */
constexpr size_t row_of(uint32_t id) {
    return id >> 1u;
}

/** Turns whole pixels into a MoTech rectangle. */
MoTechViewportRect pixels(int x, int y, int w, int h) {
    return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
            static_cast<float>(h)};
}

/** Passes the result of a MoTech pointer call on, and throws when it is a refusal. A miss is none.
 */
bool hit(int status) {
    if (status == MOTECH_ERR_NOT_FOUND) {
        return false;
    }
    if (status != MOTECH_OK) {
        throw std::runtime_error(std::string("The pointer refused a call: ") +
                                 motech_status_name(status));
    }
    return true;
}

/** The pixels of one menu unit: how often the reference output fits into an output, at least once.
 */
int menu_zoom(int width, int height) {
    constexpr auto reference_w = static_cast<float>(menu_reference_width);
    constexpr auto reference_h = static_cast<float>(menu_reference_height);
    MoTechViewportRect fit{};
    // A closed menu is laid out in an output without an area.
    if (motech_viewport_fit(static_cast<float>(width), static_cast<float>(height),
                            reference_w / reference_h, &fit) != MOTECH_OK) {
        return 1;
    }
    // One side of the fit is exact, and it gives the larger of the two quotients.
    return std::max(1, static_cast<int>(std::max(fit.w / reference_w, fit.h / reference_h)));
}

/** The centred zoombox: question, two answers, then the prompt footer. */
MenuLayout box_layout(int width, int height, int zoom) {
    const int panel_width = std::min(width, menu_box_width * zoom);
    const int panel_height = std::min(height, menu_box_height * zoom);
    MoTechUiLayout screen{};
    motech_ui_layout_compute(&screen, static_cast<float>(width), static_cast<float>(height), 0.0f,
                             0.0f);
    const MoTechRect panel = motech_ui_anchor_rect(
        &screen, MOTECH_ANCHOR_CENTER,
        {static_cast<float>(panel_width), static_cast<float>(panel_height), 0.0f, 0.0f});
    const int x = static_cast<int>(panel.x);
    const int y = static_cast<int>(panel.y);
    return {{pixels(x, y, panel_width, panel_height), width, height, zoom},
            x,
            x + kLeftUnits * zoom,
            y + kTopUnits * zoom,
            kLineUnits * zoom,
            kBoxRows,
            0,
            y + panel_height - kFooterUp * zoom,
            0};
}
} // namespace

bool MenuViewport::operator==(const MenuViewport &other) const {
    return clip.x == other.clip.x && clip.y == other.clip.y && clip.w == other.clip.w &&
           clip.h == other.clip.h && width == other.width && height == other.height &&
           zoom == other.zoom;
}

MenuLayout menu_layout(bool boxed, size_t selected, int width, int height) {
    const int zoom = menu_zoom(width, height);
    if (boxed) {
        return box_layout(width, height, zoom);
    }
    MoTechUiLayout screen{};
    motech_ui_layout_compute(&screen, static_cast<float>(width), static_cast<float>(height), 0.0f,
                             kColumnAspect);
    const int x = static_cast<int>(screen.center.x);
    const int column = static_cast<int>(screen.center.w);
    const int line = kLineUnits * zoom;
    const int visible = std::max(1, (height - kFooterUnits * zoom) / line);
    return {{pixels(x, 0, column, height), width, height, zoom},
            x,
            x + kLeftUnits * zoom,
            kTopUnits * zoom,
            line,
            visible,
            std::max(0, static_cast<int>(selected) - visible + 1),
            height - kFooterUp * zoom,
            kBackWidth * zoom};
}

std::optional<MoTechPointerPoint> MenuLayout::map(MoTechPointerPoint window, int window_width,
                                                  int window_height) const {
    if (window_width <= 0 || window_height <= 0 || view.width <= 0 || view.height <= 0) {
        return {};
    }
    const MoTechPointerSurface surface{
        static_cast<float>(window_width), static_cast<float>(window_height),
        static_cast<float>(view.width), static_cast<float>(view.height)};
    MoTechPointerPoint point{};
    if (!hit(motech_pointer_map(surface, window, &point))) {
        return {};
    }
    const MoTechPointerBox panel{1, MOTECH_POINTER_BUTTON, view.clip, {}, true};
    size_t found = 0;
    if (!hit(motech_pointer_hit(&panel, 1, point, &found))) {
        return {};
    }
    return point;
}

std::vector<MoTechPointerBox> MenuLayout::boxes(const std::vector<OptionsRow> &rows) const {
    std::vector<MoTechPointerBox> out;
    const int zoom = view.zoom;
    const int x = left - kRowHighlightLeft * zoom;
    const int right = x + static_cast<int>(view.clip.w) - kRowRightTrim * zoom;
    const int value_x = value_left() - kValueClickLeftUnits * zoom;
    const size_t end = std::min(rows.size(), static_cast<size_t>(first + visible));
    for (auto row = static_cast<size_t>(first); row < end; ++row) {
        const int y = top + (static_cast<int>(row) - first) * line - kRowHighlightTop * zoom;
        out.push_back(
            {row_id(row, false), MOTECH_POINTER_BUTTON, pixels(x, y, right - x, line), {}, true});
        if (rows[row].enabled && rows[row].adjustable && right > value_x) {
            out.push_back({row_id(row, true),
                           MOTECH_POINTER_STEPPER,
                           pixels(value_x, y, right - value_x, line),
                           {},
                           true});
        }
    }
    if (back_width > 0) {
        out.push_back(
            {kBackId, MOTECH_POINTER_BUTTON, pixels(left, footer, back_width, line), {}, true});
    }
    return out;
}

int MenuLayout::value_left() const {
    return margin + static_cast<int>(view.clip.w) / 2;
}

int MenuLayout::value_right() const {
    return margin + static_cast<int>(view.clip.w) - kValueArrowInset * view.zoom;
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
    (void)hit(motech_pointer_state_init(&state_));
}

void MenuPointer::hide() {
    if (visible_) {
        cancel();
    }
    visible_ = false;
}

/** Runs one event through MoTech over the boxes of the rows. */
MoTechPointerGesture MenuPointer::gesture(MoTechPointerEvent event,
                                          const std::vector<OptionsRow> &rows,
                                          const MenuLayout &layout) {
    const auto boxes = layout.boxes(rows);
    event.serial = ++serial_;
    MoTechPointerGesture out{};
    (void)hit(motech_pointer_step(&state_, boxes.data(), boxes.size(), &event, &out));
    return out;
}

/** Does what a gesture means to the menu. */
void MenuPointer::act(PointerMenu &menu, const MoTechPointerGesture &gesture,
                      const std::vector<OptionsRow> &rows) {
    if (gesture.id == kBackId) {
        if (gesture.kind == MOTECH_GESTURE_ACTIVATE) {
            menu.step(OptionsKey::Back);
            cancel();
        }
        return;
    }
    const size_t row = row_of(gesture.id);
    switch (gesture.kind) {
    case MOTECH_GESTURE_HOVER:
        menu.focus(row);
        return;
    case MOTECH_GESTURE_ACTIVATE:
        if (rows[row].enabled) {
            menu.focus(row);
            menu.step(OptionsKey::Confirm);
        }
        break;
    case MOTECH_GESTURE_TURN:
    case MOTECH_GESTURE_WHEEL_TURN:
        menu.focus(row);
        menu.step(gesture.turn > 0 ? OptionsKey::Right : OptionsKey::Left);
        break;
    case MOTECH_GESTURE_BACK:
        menu.step(OptionsKey::Back);
        break;
    case MOTECH_GESTURE_NONE:
    case MOTECH_GESTURE_SET_LEVEL:
        return;
    }
    cancel();
}

void MenuPointer::motion(PointerMenu &menu, std::optional<MoTechPointerPoint> point,
                         const MenuLayout &layout) {
    if (blocked_) {
        return;
    }
    visible_ = true;
    if (point) {
        const auto rows = menu.rows();
        act(menu,
            gesture({0, MOTECH_POINTER_MOVE, MOTECH_POINTER_PRIMARY, *point, 0}, rows, layout),
            rows);
    }
}

void MenuPointer::button(PointerMenu &menu, PointerButton button, bool down,
                         std::optional<MoTechPointerPoint> point, const MenuLayout &layout) {
    if (blocked_ || !visible_ || !point) {
        cancel();
        return;
    }
    const bool back = button == PointerButton::Right;
    if (back && !down) {
        return;
    }
    const auto kind = back   ? MOTECH_POINTER_BACK
                      : down ? MOTECH_POINTER_PRESS
                             : MOTECH_POINTER_RELEASE;
    const auto rows = menu.rows();
    act(menu, gesture({0, kind, MOTECH_POINTER_PRIMARY, *point, 0}, rows, layout), rows);
}

void MenuPointer::wheel(PointerMenu &menu, int x, int y, std::optional<MoTechPointerPoint> point,
                        const MenuLayout &layout) {
    if (blocked_ || !point || (x == 0 && y == 0)) {
        return;
    }
    const auto rows = menu.rows();
    const auto turned = gesture(
        {0, MOTECH_POINTER_WHEEL, MOTECH_POINTER_PRIMARY, *point, x != 0 ? x : y}, rows, layout);
    const bool over_row =
        turned.kind == MOTECH_GESTURE_WHEEL_TURN && turned.id != kBackId;
    if (over_row && rows[row_of(turned.id)].enabled && rows[row_of(turned.id)].adjustable) {
        act(menu, turned, rows);
    } else if (y != 0) {
        menu.step(y > 0 ? OptionsKey::Up : OptionsKey::Down);
    }
}
