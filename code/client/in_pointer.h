// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_motech.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** The pages of the options menu. Add a page as one new line so merges stay clean. */
enum class Page {
    Root,
    Video,
    Sound,
    Controls,
    Players,
    Gamepad,
    Mouse,
    Keyboard,
    Buttons,
    Game,
    Cheats,
    Developer
};
/** A menu navigation request, from a key, a pad button or a pointer click. */
enum class OptionsKey { None, Up, Down, Left, Right, Confirm, Back };

/** One row of the menu as it is drawn: its label, its value text and what the pointer may do. */
struct OptionsRow {
    std::string label, value;
    bool enabled = true, adjustable = false;
    /** The fill of a slider in percent, or below zero for a row that has none. */
    int level = -1;
    /** Why a disabled row cannot be changed, for the help line. */
    std::string why{};
    /** The widest value the row can show, so its left arrow stays put. Empty when only the value
     *  now shown is known. */
    std::string widest{};
};
/** What the pointer needs of a menu: its rows, a way to focus a row and a way to step it. */
struct PointerMenu {
    /** The rows now on the page. */
    virtual std::vector<OptionsRow> rows() = 0;
    /** Moves the selection to a row. */
    virtual void focus(size_t row) = 0;
    /** Applies a navigation request to the selected row or page. */
    virtual void step(OptionsKey key) = 0;
    virtual ~PointerMenu() = default;
};

/* The menu is laid out on a canvas of 640 by 480 units, the 4:3 picture of the game. Heights are
 * given in its field lines, of which 224 fill the canvas. One scale turns units into pixels on both
 * axes, so no shape of output stretches anything. */
inline constexpr float menu_canvas_width = 640.0f, menu_canvas_height = 480.0f;
/** The height of one field line, in units. */
inline constexpr float menu_line = menu_canvas_height / 224.0f;
/** The line height of row text, in units, and of the page title. */
inline constexpr float menu_text_height = 10.0f * menu_line, menu_title_height = 16.0f * menu_line;
/** The columns of a page, in units from its left edge. */
inline constexpr float menu_title_x = 32.0f, menu_label_x = 64.0f, menu_value_edge = 540.0f,
                       menu_right_arrow_x = 556.0f, menu_arrow_width = 32.0f,
                       menu_value_room = 300.0f;
/** The reach of a row under the pointer, in units from the left edge of the page. */
inline constexpr float menu_row_left = 32.0f, menu_row_right = 588.0f;
/** The prompts: where each picture and word start, and the right edge of the Back prompt. */
inline constexpr float menu_back_x = 32.0f, menu_back_word_x = 64.0f, menu_select_x = 165.0f,
                       menu_select_word_x = 197.0f, menu_back_right = 160.0f;
/** The field lines of a plain row and of a row with a bar under its label. */
inline constexpr float menu_row_lines = 10.0f, menu_slider_lines = 22.0f;
/** The width of the zoombox in units, and where its answers start, in units and lines. */
inline constexpr float menu_box_width = 384.0f, menu_box_label_x = 24.0f;
inline constexpr float menu_box_answer_line = 16.0f;
/** The inset of the zoombox frame, in units. */
inline constexpr float menu_box_edge = 8.0f;

/** True on a host that is used by touch, whose rows are at least 44 pt high. */
#ifdef __ANDROID__
inline constexpr bool menu_touch_host = true;
#else
inline constexpr bool menu_touch_host = false;
#endif

/** The text with every character that the menu font lacks shown as a question mark. */
std::string menu_printable(std::string_view text);
/** The width of a row text in units. */
float menu_text_width(std::string_view text);
/** Where the left arrow of a row starts, in units, clear of the widest value of the row. */
float menu_left_arrow(const OptionsRow &row);

/** Where the menu sits in the output, in output pixels, and the pixels of one unit. */
struct MenuViewport {
    MoTechViewportRect clip;
    int width, height;
    float scale;
    bool operator==(const MenuViewport &other) const;
};

/** A row that is on screen: its index, its top and its pitch in output pixels. */
struct PlacedRow {
    size_t row;
    int y, height;
};

/** The placement of the menu inside an output. */
struct MenuLayout {
    MenuViewport view;
    /** The output pixel of unit 0 across and of line 0 down. */
    float origin_x, origin_y;
    /** The lines the rows may use, and the lines of the help and of the prompts. */
    float top_line, bottom_line, help_line, prompt_line;
    /** The least lines of one row, more than none on a touch host. */
    float min_lines;
    size_t selected;
    bool boxed;
    /** The output pixel of a place in units across. */
    int x(float units) const;
    /** The output pixel of a place in field lines down. */
    int y(float lines) const;
    /** A length in units as output pixels. */
    int length(float units) const;
    /** The rows on screen. A long page scrolls so that one row past the selected one shows. */
    std::vector<PlacedRow> place(const std::vector<OptionsRow> &rows) const;
    /** The output pixel under a window point, or nothing when it falls outside the menu. */
    std::optional<MoTechPointerPoint> map(MoTechPointerPoint window, int window_width,
                                          int window_height) const;
    /** The boxes the pointer can hit: one for each row on screen, and over it one for the value of
     *  a row that can be adjusted. The last box is the Back prompt, outside a zoombox. */
    std::vector<MoTechPointerBox> boxes(const std::vector<OptionsRow> &rows) const;
};
/** Lays out the rows of a page, or of the zoombox over it, in an output of the given size. The page
 *  is a centred column of 640 units. A wider output leaves room at the sides and a narrower one
 *  fills its width and leaves room below. */
MenuLayout menu_layout(bool boxed, size_t selected, int width, int height,
                       bool touch = menu_touch_host);

/** The pointer buttons that act on the menu. */
enum class PointerButton { Left, Right };
/** Turns the MoTech gestures of the mouse into menu focus and steps. */
class MenuPointer {
  public:
    /** Retargets the pointer to a layout and selection. A change cancels a press in flight. */
    void target(const MenuLayout &layout, Page screen, size_t selection, bool blocked);
    /** Drops a press in flight. */
    void cancel();
    /** Hides the pointer and drops a press in flight. */
    void hide();
    /** Shows the pointer and focuses the row under it. */
    void motion(PointerMenu &menu, std::optional<MoTechPointerPoint> point,
                const MenuLayout &layout);
    /** Turns a value on press, confirms a row on release over the row that was pressed, and steps
     *  back on the right button. */
    void button(PointerMenu &menu, PointerButton button, bool down,
                std::optional<MoTechPointerPoint> point, const MenuLayout &layout);
    /** Steps a value row under the pointer or the selection with the wheel. */
    void wheel(PointerMenu &menu, int x, int y, std::optional<MoTechPointerPoint> point,
               const MenuLayout &layout);
    /** True while the pointer is shown. */
    bool visible() const {
        return visible_;
    }

  private:
    MoTechPointerGesture gesture(MoTechPointerEvent event, const std::vector<OptionsRow> &rows,
                                 const MenuLayout &layout);
    void act(PointerMenu &menu, const MoTechPointerGesture &gesture,
             const std::vector<OptionsRow> &rows);

    std::optional<MenuViewport> view_;
    Page screen_ = Page::Root;
    size_t selection_ = 0;
    bool blocked_ = true, visible_ = false;
    MoTechPointerState state_{};
    uint64_t serial_ = 0;
};
