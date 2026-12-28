// SPDX-License-Identifier: GPL-3.0-or-later
// Menu geometry and the pointer that drives the options menu.
#include "in_pointer.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
/** The safe margin at the top and bottom of a tall output, as a part of its height. */
constexpr float kSafePart = 0.05f;
/** The line of the help on a 4:3 page, and the lines the rows keep clear of it. */
constexpr float kHelpLine = 206.0f, kHelpGap = 4.0f;
/** The lines of a question box below its answers. */
constexpr float kBoxFootLines = 6.0f;
constexpr int kBoxRows = 2;
/** The units between a value and what stands left of it, and the least room a value has. */
constexpr float kValueGap = 8.0f, kValueLeast = 64.0f;
/** A touch target of 44 pt on a screen whose short side holds 390 pt. */
constexpr float kTouchPart = 44.0f / 390.0f;

/** A box id holds the row in its upper bits and in the lowest bit whether it is the value box. */
constexpr uint32_t row_id(size_t row, bool value) {
    return (static_cast<uint32_t>(row) << 1u) | (value ? 1u : 0u);
}

/** The ids of the Back hint and of the arrows of a tab, above every row id. */
constexpr uint32_t kBackId = UINT32_MAX, kTabRightId = kBackId - 1, kTabLeftId = kBackId - 2;

/** The row a box id belongs to. */
constexpr size_t row_of(uint32_t id) {
    return id >> 1u;
}

/** A MoTech rectangle between two pixel edges across and two down. */
MoTechViewportRect between(int x0, int y0, int x1, int y1) {
    return {static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1 - x0),
            static_cast<float>(y1 - y0)};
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

/** The lines one row takes. */
float lines_of(const OptionsRow &row, float min_lines) {
    return std::max(row.level >= 0 ? menu_slider_lines : menu_row_lines, min_lines);
}
} // namespace

float menu_value_room(const OptionsRow &row) {
    const float label = dfs::sys::menu_text_width(dfs::sys::MenuFace::Large, row.label);
    const float left = menu_label_x + label + kValueGap + menu_arrow_width;
    return std::max(menu_value_edge - left, kValueLeast);
}

float menu_left_arrow(const OptionsRow &row) {
    const float widest = std::max(dfs::sys::menu_text_width(dfs::sys::MenuFace::Large, row.value),
                                  dfs::sys::menu_text_width(dfs::sys::MenuFace::Large, row.widest));
    return menu_value_edge - std::min(widest, menu_value_room(row)) - menu_arrow_width;
}

bool MenuViewport::operator==(const MenuViewport &other) const {
    const bool same_origin =
        clip.x == other.clip.x && clip.y == other.clip.y && clip.w == other.clip.w;
    const bool same_size = clip.h == other.clip.h && width == other.width && height == other.height;
    return same_origin && same_size && scale == other.scale;
}

int MenuLayout::x(float units) const {
    return static_cast<int>(std::lround(origin_x + units * view.scale));
}

int MenuLayout::y(float lines) const {
    return static_cast<int>(std::lround(origin_y + lines * menu_line * view.scale));
}

int MenuLayout::length(float units) const {
    return static_cast<int>(std::lround(units * view.scale));
}

/** Lays the question box out in the middle of the output. */
static void place_box(MenuLayout &out, float width, float height) {
    const float line = menu_line * out.view.scale;
    out.top_line = menu_answer_line;
    out.bottom_line = out.top_line + kBoxRows * std::max(menu_row_lines, out.min_lines);
    out.help_line = out.bottom_line;
    const float w = menu_box_width * out.view.scale;
    const float h = (out.bottom_line + kBoxFootLines) * line;
    out.origin_x = (width - w) / 2;
    out.origin_y = (height - h) / 2;
    out.view.clip = {out.origin_x, out.origin_y, w, h};
}

MenuLayout menu_layout(MenuPart part, size_t selected, int width, int height, bool touch) {
    MenuLayout out{};
    out.selected = selected;
    out.part = part;
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    MoTechViewportRect canvas{};
    // A closed menu is laid out in an output without an area.
    if (motech_viewport_fit(w, h, menu_canvas_width / menu_canvas_height, &canvas) != MOTECH_OK) {
        return out;
    }
    const float scale = canvas.w / menu_canvas_width;
    const float line = menu_line * scale;
    if (touch) {
        out.min_lines = std::min(w, h) * kTouchPart / line;
    }
    out.view = {{canvas.x, 0.0f, canvas.w, h}, width, height, scale};
    if (part == MenuPart::Box) {
        place_box(out, w, h);
        return out;
    }
    out.origin_x = canvas.x;
    out.top_line = part == MenuPart::Tab ? menu_link_line : menu_setting_line;
    out.help_line = kHelpLine;
    // The canvas leaves room above and below in an output narrower than 4:3. The page starts at the
    // safe edge there and its help stands at the other one.
    if (canvas.y > 0.0f) {
        const float lines = h / line, safe = lines * kSafePart;
        const float down = std::max(0.0f, safe - menu_tab_line);
        out.origin_y = down * line;
        out.help_line = lines - safe - menu_small_lines - down;
    }
    out.bottom_line = out.help_line - kHelpGap;
    return out;
}

std::vector<PlacedRow> MenuLayout::place(const std::vector<OptionsRow> &rows) const {
    std::vector<PlacedRow> out;
    if (rows.empty()) {
        return out;
    }
    const float room = bottom_line - top_line;
    const size_t at = std::min(selected, rows.size() - 1);
    const size_t last = std::min(at + 1, rows.size() - 1);
    size_t first = last;
    float used = lines_of(rows[last], min_lines);
    while (first > 0 && used + lines_of(rows[first - 1], min_lines) <= room) {
        used += lines_of(rows[--first], min_lines);
    }
    first = std::min(first, at);
    float line = top_line;
    for (size_t row = first; row < rows.size(); ++row) {
        const float next = line + lines_of(rows[row], min_lines);
        // The selected row shows even when the output has no room for it.
        if (next > bottom_line + 0.5f && row > at) {
            break;
        }
        out.push_back({row, line, y(line), y(next) - y(line)});
        line = next;
    }
    return out;
}

std::optional<MoTechPointerPoint> MenuLayout::map(MoTechPointerPoint window, int window_width,
                                                  int window_height) const {
    const bool no_window = window_width <= 0 || window_height <= 0;
    const bool no_view = view.width <= 0 || view.height <= 0;
    if (no_window || no_view) {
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

/** The box over what turns the value of a row: the bar of a slider, else the value and its arrows.
 */
static MoTechViewportRect turning_box(const MenuLayout &layout, const OptionsRow &row,
                                      const PlacedRow &placed) {
    const int bottom = placed.y + placed.height;
    if (row.level >= 0) {
        return between(layout.x(menu_slider_x), placed.y + placed.height / 2,
                       layout.x(menu_slider_right), bottom);
    }
    return between(layout.x(menu_left_arrow(row)), placed.y,
                   layout.x(menu_right_arrow_x + menu_arrow_width), bottom);
}

std::vector<MoTechPointerBox> MenuLayout::boxes(const std::vector<OptionsRow> &rows) const {
    std::vector<MoTechPointerBox> out;
    const bool boxed = part == MenuPart::Box;
    const int left = x(boxed ? menu_box_edge : menu_row_left);
    const int right = x(boxed ? menu_box_width - menu_box_edge : menu_row_right);
    const auto button = [&](uint32_t id, const MoTechViewportRect &rect) {
        out.push_back({id, MOTECH_POINTER_BUTTON, rect, {}, true});
    };
    for (const PlacedRow &placed : place(rows)) {
        const OptionsRow &row = rows[placed.row];
        button(row_id(placed.row, false), between(left, placed.y, right, placed.y + placed.height));
        if (row.enabled && row.adjustable) {
            out.push_back({row_id(placed.row, true),
                           MOTECH_POINTER_STEPPER,
                           turning_box(*this, row, placed),
                           {},
                           true});
        }
    }
    const float pitch = std::max(menu_row_lines, min_lines);
    if (part == MenuPart::Page) {
        button(kBackId, between(x(menu_hint_left), y(menu_hint_line), x(menu_hint_right),
                                y(menu_hint_line + pitch)));
    } else if (part == MenuPart::Tab) {
        const int top = y(menu_tab_line), bottom = y(menu_tab_line + pitch);
        button(kTabLeftId,
               between(x(menu_tab_left_x), top, x(menu_tab_left_x + menu_arrow_width), bottom));
        button(kTabRightId,
               between(x(menu_tab_right_x), top, x(menu_tab_right_x + menu_arrow_width), bottom));
    }
    return out;
}

void MenuPointer::target(const MenuLayout &layout, Page screen, size_t selection, bool blocked) {
    const bool same_place = view_ == layout.view && screen_ == screen;
    if (same_place && selection_ == selection && blocked_ == blocked) {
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

/** The key a box beside the rows stands for, or none for the box of a row. */
static OptionsKey key_of(uint32_t id) {
    switch (id) {
    case kBackId:
        return OptionsKey::Back;
    case kTabLeftId:
        return OptionsKey::Left;
    case kTabRightId:
        return OptionsKey::Right;
    default:
        return OptionsKey::None;
    }
}

/** Does what a gesture means to the menu. */
void MenuPointer::act(PointerMenu &menu, const MoTechPointerGesture &gesture,
                      const std::vector<OptionsRow> &rows) {
    if (const OptionsKey key = key_of(gesture.id);
        key != OptionsKey::None && gesture.kind != MOTECH_GESTURE_BACK) {
        if (gesture.kind == MOTECH_GESTURE_ACTIVATE) {
            menu.step(key);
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
        // A locked row says why, and the menu answers with the sound of a refusal.
        menu.focus(row);
        menu.step(OptionsKey::Confirm);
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
    const auto button_kind = down ? MOTECH_POINTER_PRESS : MOTECH_POINTER_RELEASE;
    const auto kind = back ? MOTECH_POINTER_BACK : button_kind;
    const auto rows = menu.rows();
    act(menu, gesture({0, kind, MOTECH_POINTER_PRIMARY, *point, 0}, rows, layout), rows);
}

void MenuPointer::wheel(PointerMenu &menu, int x, int y, std::optional<MoTechPointerPoint> point,
                        const MenuLayout &layout) {
    const bool no_motion = x == 0 && y == 0;
    if (blocked_ || !point || no_motion) {
        return;
    }
    const auto rows = menu.rows();
    const auto turned = gesture(
        {0, MOTECH_POINTER_WHEEL, MOTECH_POINTER_PRIMARY, *point, x != 0 ? x : y}, rows, layout);
    const bool over_row =
        turned.kind == MOTECH_GESTURE_WHEEL_TURN && key_of(turned.id) == OptionsKey::None;
    if (over_row && rows[row_of(turned.id)].enabled && rows[row_of(turned.id)].adjustable) {
        act(menu, turned, rows);
    } else if (y != 0) {
        menu.step(y > 0 ? OptionsKey::Up : OptionsKey::Down);
    }
}
