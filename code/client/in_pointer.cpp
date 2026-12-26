// SPDX-License-Identifier: GPL-3.0-or-later
// Menu geometry and the pointer that drives the options menu.
#include "in_pointer.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
/** The safe margin at the top and bottom of a tall output, as a part of its height. */
constexpr float kSafePart = 0.05f;
/** The line the title band starts on. */
constexpr float kTitleBandLine = 8.0f;
/** The lines of a 4:3 page: the first row, the prompts, and how far the help stands above them. */
constexpr float kFirstRowLine = 32.0f, kPromptLine = 206.0f, kHelpAbovePrompt = 12.0f;
/** The lines of a zoombox below its answers. */
constexpr float kBoxFootLines = 6.0f;
constexpr int kBoxRows = 2;
/** A touch target of 44 pt on a screen whose short side holds 390 pt. */
constexpr float kTouchPart = 44.0f / 390.0f;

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

std::string menu_printable(std::string_view text) {
    constexpr unsigned char continuation_mask = 0xc0, continuation = 0x80;
    std::string out;
    for (const char ch : text) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte >= MOTECH_FONT_FIRST && byte <= MOTECH_FONT_LAST) {
            out += ch;
        } else if ((byte & continuation_mask) != continuation) {
            // One mark for each character, whose further UTF-8 bytes add none.
            out += '?';
        }
    }
    return out;
}

float menu_text_width(std::string_view text) {
    float width = 0.0f;
    const float em = menu_text_height / motech_font_line_height(1.0f);
    if (const int status = motech_font_measure(menu_printable(text).c_str(), em, &width);
        status != MOTECH_OK) {
        throw std::logic_error(std::string("The font refused a text: ") +
                               motech_status_name(status));
    }
    return width;
}

float menu_left_arrow(const OptionsRow &row) {
    const float widest = std::max(menu_text_width(row.value), menu_text_width(row.widest));
    return menu_value_edge - std::min(widest, menu_value_room) - menu_arrow_width;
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

MenuLayout menu_layout(bool boxed, size_t selected, int width, int height, bool touch) {
    MenuLayout out{};
    out.selected = selected;
    out.boxed = boxed;
    // A closed menu is laid out in an output without an area.
    if (width <= 0 || height <= 0) {
        return out;
    }
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    const float scale = std::min(w / menu_canvas_width, h / menu_canvas_height);
    const float line = menu_line * scale;
    if (touch) {
        out.min_lines = std::min(w, h) * kTouchPart / line;
    }
    if (boxed) {
        const float pitch = std::max(menu_row_lines, out.min_lines);
        out.top_line = menu_box_answer_line;
        out.bottom_line = out.top_line + kBoxRows * pitch;
        const float box_w = menu_box_width * scale;
        const float box_h = (out.bottom_line + kBoxFootLines) * line;
        out.origin_x = (w - box_w) / 2;
        out.origin_y = (h - box_h) / 2;
        out.help_line = out.prompt_line = out.bottom_line;
        out.view = {{out.origin_x, out.origin_y, box_w, box_h}, width, height, scale};
        return out;
    }
    const float column = menu_canvas_width * scale;
    out.origin_x = (w - column) / 2;
    out.top_line = kFirstRowLine;
    out.prompt_line = kPromptLine;
    // An output narrower than 4:3 is taller than the canvas, so its page keeps to the safe edges.
    if (w * menu_canvas_height < h * menu_canvas_width) {
        const float lines = h / line;
        const float safe = lines * kSafePart;
        const float down = std::max(0.0f, safe - kTitleBandLine);
        out.origin_y = down * line;
        out.prompt_line = lines - safe - std::max(menu_row_lines, out.min_lines) - down;
    }
    out.help_line = out.prompt_line - kHelpAbovePrompt;
    out.bottom_line = out.help_line;
    out.view = {{out.origin_x, 0.0f, column, h}, width, height, scale};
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
        out.push_back({row, y(line), y(next) - y(line)});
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

std::vector<MoTechPointerBox> MenuLayout::boxes(const std::vector<OptionsRow> &rows) const {
    std::vector<MoTechPointerBox> out;
    const int left = x(boxed ? menu_box_edge : menu_row_left);
    const int right = x(boxed ? menu_box_width - menu_box_edge : menu_row_right);
    for (const PlacedRow &placed : place(rows)) {
        const OptionsRow &row = rows[placed.row];
        const int bottom = placed.y + placed.height;
        out.push_back({row_id(placed.row, false),
                       MOTECH_POINTER_BUTTON,
                       between(left, placed.y, right, bottom),
                       {},
                       true});
        if (row.enabled && row.adjustable) {
            out.push_back({row_id(placed.row, true),
                           MOTECH_POINTER_STEPPER,
                           between(x(menu_left_arrow(row)), placed.y, right, bottom),
                           {},
                           true});
        }
    }
    if (!boxed) {
        const float pitch = std::max(menu_row_lines, min_lines);
        out.push_back(
            {kBackId,
             MOTECH_POINTER_BUTTON,
             between(x(menu_back_x), y(prompt_line), x(menu_back_right), y(prompt_line + pitch)),
             {},
             true});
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
    const bool over_row = turned.kind == MOTECH_GESTURE_WHEEL_TURN && turned.id != kBackId;
    if (over_row && rows[row_of(turned.id)].enabled && rows[row_of(turned.id)].adjustable) {
        act(menu, turned, rows);
    } else if (y != 0) {
        menu.step(y > 0 ? OptionsKey::Up : OptionsKey::Down);
    }
}
