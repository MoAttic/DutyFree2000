// SPDX-License-Identifier: GPL-3.0-or-later
// The one view of the MoTech console: the events that edit it and the quads that draw it. The log,
// the echo, the history with its draft, the line with its cursor and the scrollback are all state
// of the MoTech console, and nothing here keeps a copy.
#include "client/in_pointer.h"
#include "ui_public.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
#include <motech/viewport.h>
}

namespace sys = dfs::sys;

namespace {
/** The USB scancodes of the editing keys that no menu or default bind names. */
constexpr int kHome = 74, kPageUp = 75, kDelete = 76, kEnd = 77, kPageDown = 78;
/** Log lines the wheel scrolls for one notch. */
constexpr int kWheelLines = 3;
/** The part of the output that the drawer covers from the top. */
constexpr float kDrawerShare = 0.45f;
constexpr float kTextMin = 14.0f, kTextDivisor = 36.0f;
/** The height of a row as a multiple of its letters, and the caret and edge as parts of them. */
constexpr float kRowSpacing = 1.25f, kCaretShare = 0.125f;
constexpr float kSafePercent = 2.5f, kPercent = 100.0f;
constexpr uint32_t kDrawerFill = 0x000028e8u, kEdgeColor = 0x3838c8ffu;
constexpr uint32_t kOutputColor = 0xc7c7c7ffu, kCommandColor = 0x00efefffu;
constexpr uint32_t kCueColor = 0xa0a0a0ffu, kCaretColor = 0xffffffffu;
/** The bits that mark a byte inside a UTF-8 character. */
constexpr unsigned kTopBits = 0xC0u, kContinuation = 0x80u;

/** Moves the cursor, erases or submits. A held Enter submits once. */
void edit_line(MoTechConsole *console, int code, bool repeat) {
    switch (code) {
    case binding::Enter:
    case binding::KeypadEnter:
        if (!repeat) {
            // A command that fails has said so in the log.
            (void)motech_console_submit(console);
        }
        break;
    case binding::Backspace:
        motech_console_input_backspace(console);
        break;
    case kDelete:
        motech_console_input_delete(console);
        break;
    case binding::Left:
        motech_console_input_move(console, MOTECH_CONSOLE_MOVE_LEFT);
        break;
    case binding::Right:
        motech_console_input_move(console, MOTECH_CONSOLE_MOVE_RIGHT);
        break;
    case kHome:
        motech_console_input_move(console, MOTECH_CONSOLE_MOVE_HOME);
        break;
    case kEnd:
        motech_console_input_move(console, MOTECH_CONSOLE_MOVE_END);
        break;
    default:
        break;
    }
}

/** Recalls history, scrolls the log or edits the line. */
void console_key(MoTechConsole *console, int code, bool repeat) {
    switch (code) {
    case binding::Up:
        motech_console_history_previous(console);
        break;
    case binding::Down:
        motech_console_history_next(console);
        break;
    case kPageUp:
        motech_console_scroll_pages(console, 1);
        break;
    case kPageDown:
        motech_console_scroll_pages(console, -1);
        break;
    default:
        edit_line(console, code, repeat);
        break;
    }
}

/** Types the printable ASCII of a text, which is what the menu fonts and the commands hold. */
void type_text(MoTechConsole *console, std::string_view text) {
    std::string typed;
    std::ranges::copy_if(text, std::back_inserter(typed),
                         [](char ch) { return ch >= ' ' && ch <= '~'; });
    motech_console_input_text(console, typed.c_str());
}

/** The width of a text in the font of the console, in units. */
float units(std::string_view text) {
    return sys::menu_text_width(sys::MenuFace::Small, text);
}

/** The bytes of the longest start of a text that is no wider than the limit. */
size_t fitting(std::string_view text, float limit) {
    size_t fits = 0, most = text.size();
    while (fits < most) {
        const size_t half = fits + (most - fits + 1) / 2;
        if (units(text.substr(0, half)) <= limit) {
            fits = half;
        } else {
            most = half - 1;
        }
    }
    return fits;
}

/** Where a line too wide for its row breaks: behind the last word that fits, else inside a word. */
size_t break_at(std::string_view line, size_t fits) {
    size_t take = std::max<size_t>(fits, 1);
    if (const size_t space = line.rfind(' ', take); space != std::string_view::npos && space > 0) {
        return space;
    }
    const auto inside = [line](size_t at) {
        return at < line.size() &&
               (static_cast<unsigned char>(line[at]) & kTopBits) == kContinuation;
    };
    while (take > 1 && inside(take)) {
        --take;
    }
    return take;
}

/** Cuts a log line into the rows that fit the width. An empty line is one row. */
std::vector<std::string_view> rows_of(std::string_view text, float limit) {
    std::vector<std::string_view> rows;
    do {
        const std::string_view line = text.substr(0, text.find('\n'));
        const size_t fits = fitting(line, limit);
        const size_t take = fits < line.size() ? break_at(line, fits) : line.size();
        rows.push_back(text.substr(0, take));
        text.remove_prefix(take);
        // The space or line feed at a break shows on neither row.
        const std::string_view blanks = " \n";
        if (!text.empty() && blanks.find(text.front()) != std::string_view::npos) {
            text.remove_prefix(1);
        }
    } while (!text.empty());
    return rows;
}

/** Where the parts of the drawer lie, in output pixels. */
struct Drawer {
    float left, right; /**< The sides of the text. */
    float bottom;      /**< The lower edge of the drawer. */
    float line, row;   /**< The height of the letters and of a row. */
    float scale;       /**< Pixels of one unit. */
    size_t rows;       /**< The log rows above the prompt. */
};

/** Lays the drawer out on an output. */
Drawer drawer_of(float width, float height, float unit, float safe_percent) {
    Drawer out{};
    out.line = std::max(kTextMin, unit / kTextDivisor);
    out.row = out.line * kRowSpacing;
    out.scale = out.line / (menu_small_lines * menu_line);
    const float inset = std::max(safe_percent, kSafePercent) / kPercent;
    out.left = width * inset;
    out.right = width - out.left;
    out.bottom = std::round(height * kDrawerShare);
    const float log = out.bottom - height * inset - out.row;
    out.rows = log > 0.0f ? static_cast<size_t>(log / out.row) : 0;
    return out;
}

/** Counts the log lines that the drawer holds whole, walking from a first line. */
size_t lines_held(const MoTechConsole *console, const Drawer &drawer, size_t count, bool upward) {
    const float limit = (drawer.right - drawer.left) / drawer.scale;
    const size_t end = motech_console_log_count(console) - motech_console_scroll_offset(console);
    size_t held = 0, used = 0;
    for (; held < count; ++held) {
        const size_t index = upward ? end - 1 - held : held;
        used += rows_of(motech_console_log_line(console, index), limit).size();
        if (used > drawer.rows) {
            break;
        }
    }
    return held;
}

/** Tells the console what shows, so a page moves by it and scrolling stops at the oldest line. */
void fit_view(MoTechConsole *console, const Drawer &drawer) {
    const size_t count = motech_console_log_count(console);
    const size_t oldest = lines_held(console, drawer, count, false);
    const size_t end = count - motech_console_scroll_offset(console);
    motech_console_set_view(console, lines_held(console, drawer, end, true), oldest);
}

/** Draws the log upward from the last line of the view. A submitted command has its own color. */
void draw_log(MenuRenderer &menu, const MoTechConsole *console, const Drawer &drawer) {
    const float limit = (drawer.right - drawer.left) / drawer.scale;
    const float prompt = drawer.bottom - drawer.row;
    size_t used = 0;
    size_t index = motech_console_log_count(console) - motech_console_scroll_offset(console);
    while (index-- > 0 && used < drawer.rows) {
        const auto rows = rows_of(motech_console_log_line(console, index), limit);
        const uint32_t color =
            motech_console_log_is_command(console, index) ? kCommandColor : kOutputColor;
        for (size_t back = rows.size(); back-- > 0 && used < drawer.rows;) {
            const float y = prompt - static_cast<float>(++used) * drawer.row;
            menu.text(sys::MenuFace::Small,
                      {static_cast<int>(drawer.left), static_cast<int>(y), drawer.scale},
                      rows[back], color);
        }
    }
}

/** Draws how many lines are newer than the view, and returns where the prompt must end. */
float draw_cue(MenuRenderer &menu, const MoTechConsole *console, const Drawer &drawer) {
    const size_t newer = motech_console_scroll_offset(console);
    if (newer == 0) {
        return drawer.right;
    }
    const std::string words = std::to_string(newer) + (newer == 1 ? " newer line" : " newer lines");
    const float left = drawer.right - units(words) * drawer.scale;
    menu.text(sys::MenuFace::Small,
              {static_cast<int>(left), static_cast<int>(drawer.bottom - drawer.row), drawer.scale},
              words, kCueColor);
    return left - drawer.row;
}

/** Draws the pending line behind the prompt with a caret at the cursor. A line wider than its room
 *  shows the part that ends at the cursor. */
void draw_prompt(MenuRenderer &menu, const MoTechConsole *console, const Drawer &drawer,
                 float right) {
    constexpr size_t lead = sizeof(MOTECH_CONSOLE_PROMPT) - 1;
    std::string shown = std::string(MOTECH_CONSOLE_PROMPT) + motech_console_input_line(console);
    size_t caret = lead + motech_console_input_cursor(console);
    const float caret_wide = std::max(1.0f, drawer.line * kCaretShare);
    const float room = (right - drawer.left - caret_wide) / drawer.scale;
    while (caret > lead && units(std::string_view(shown).substr(0, caret)) > room) {
        shown.erase(lead, 1);
        --caret;
    }
    const int y = static_cast<int>(drawer.bottom - drawer.row);
    const sys::Rect cut{static_cast<int>(drawer.left), y, static_cast<int>(right - drawer.left),
                        static_cast<int>(drawer.row)};
    menu.sink.clip(&cut);
    menu.text(sys::MenuFace::Small, {cut.x, y, drawer.scale}, shown, kCommandColor);
    const float before = units(std::string_view(shown).substr(0, caret)) * drawer.scale;
    menu.sink.fill({static_cast<int>(drawer.left + before), y, static_cast<int>(caret_wide),
                    static_cast<int>(drawer.line)},
                   kCaretColor);
    menu.sink.clip(nullptr);
}
} // namespace

void console_input(MoTechConsole *console, const sys::Event &event, int toggle) {
    if (event.type == sys::EventType::Text) {
        type_text(console, event.text);
    } else if (event.type == sys::EventType::Wheel) {
        motech_console_scroll(console, static_cast<ptrdiff_t>(event.dy) * kWheelLines);
    } else if (event.type == sys::EventType::KeyDown && event.code != toggle) {
        console_key(console, event.code, event.repeat);
    }
}

void MenuRenderer::console(MoTechConsole *shown, sys::Size viewport, float safe_percent) {
    const auto width = static_cast<float>(viewport.w);
    const auto height = static_cast<float>(viewport.h);
    float unit = 0.0f;
    if (!motech_console_is_open(shown) || motech_viewport_unit(width, height, &unit) != MOTECH_OK) {
        return;
    }
    const Drawer drawer = drawer_of(width, height, unit, safe_percent);
    const int bottom = static_cast<int>(drawer.bottom);
    sink.fill({0, 0, viewport.w, bottom}, kDrawerFill);
    sink.fill({0, bottom, viewport.w, static_cast<int>(std::max(2.0f, drawer.line * kCaretShare))},
              kEdgeColor);
    fit_view(shown, drawer);
    draw_log(*this, shown, drawer);
    draw_prompt(*this, shown, drawer, draw_cue(*this, shown, drawer));
}
