// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_menu_art.h"
#include "sys/sys_motech.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/** The tabs of the options menu and then their pages. Add one as a new line so merges stay clean.
 */
enum class Page {
    Video,
    Sound,
    Controls,
    Game,
    Cheats,
    Developer,
    Display,
    Graphics,
    Hud,
    Volume,
    Output,
    Players,
    Ports,
    Gamepad,
    Sticks,
    Mouse,
    Motion,
    Keyboard,
    Buttons,
    Edition,
    Cards,
    Bodies,
    Unlocks,
    Runtime,
    Capture,
    Logs
};
/** What the menu shows: a tab with the list of its pages, a page of settings, or the box of a
 *  question over either. */
enum class MenuPart { Tab, Page, Box };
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

/* The menu is laid out on a canvas of 640 by 480 units, the 4:3 picture of the game, on the lines
 * of its pause menu. The columns of the settings stand 16 units further out on each side than
 * there, which gives the longest cursor name its room. Heights are given in its field lines, of
 * which 224 fill the canvas. One scale turns units into pixels on both axes, so no shape of output
 * stretches anything. */
inline constexpr float menu_canvas_width = 640.0f, menu_canvas_height = 480.0f;
/** The height of one field line, in units. */
inline constexpr float menu_line = dfs::sys::kMenuLine;
/** The lines the tab name, the Back hint and the first row of a tab and of a page start on. */
inline constexpr float menu_tab_line = 26.0f, menu_hint_line = 42.0f, menu_link_line = 68.0f,
                       menu_setting_line = 88.0f;
/** The lines of the font of the hints and of the arrows. */
inline constexpr float menu_small_lines = 12.0f, menu_arrow_lines = 8.0f;
/** The middle of a page, and the columns of its settings, in units from its left edge. */
inline constexpr float menu_middle = menu_canvas_width / 2;
inline constexpr float menu_label_x = 112.0f, menu_value_edge = 528.0f, menu_right_arrow_x = 544.0f,
                       menu_arrow_width = 32.0f;
/** The arrows beside the name of a tab, a third of the canvas from the middle. */
inline constexpr float menu_tab_left_x = menu_middle - menu_canvas_width / 3 - 28.0f,
                       menu_tab_right_x = menu_middle + menu_canvas_width / 3 + 12.0f;
/** The bar of a slider: its columns, and its lines below the top of its row. */
inline constexpr float menu_slider_x = 112.0f, menu_slider_right = 368.0f, menu_slider_line = 16.0f,
                       menu_slider_height = 6.0f;
/** The reach of a row and of the Back hint under the pointer, in units. */
inline constexpr float menu_row_left = 80.0f, menu_row_right = 584.0f, menu_hint_left = 240.0f,
                       menu_hint_right = 400.0f;
/** The field lines of a plain row and of a row with a bar under its label. */
inline constexpr float menu_row_lines = 14.0f, menu_slider_lines = 28.0f;
/** The question box: its width in units, and the lines its question and its answers start on. */
inline constexpr float menu_box_width = 336.0f, menu_question_line = 7.0f, menu_answer_line = 22.0f;
/** The border of its frame, in units across and in lines down. */
inline constexpr float menu_box_edge = 8.0f, menu_box_edge_lines = 4.0f;

/** True on a host that is used by touch, whose rows are at least 44 pt high. */
#ifdef __ANDROID__
inline constexpr bool menu_touch_host = true;
#else
inline constexpr bool menu_touch_host = false;
#endif

/** The units the value of a row may take, clear of its label and of its left arrow. */
float menu_value_room(const OptionsRow &row);
/** Where the left arrow of a row starts, in units, clear of the widest value of the row. */
float menu_left_arrow(const OptionsRow &row);

/** Where the menu sits in the output, in output pixels, and the pixels of one unit. */
struct MenuViewport {
    MoTechViewportRect clip;
    int width, height;
    float scale;
    bool operator==(const MenuViewport &other) const;
};

/** A row that is on screen: its index, its first field line, and its top and its pitch in output
 *  pixels. */
struct PlacedRow {
    size_t row;
    float line;
    int y, height;
};

/** The placement of the menu inside an output. */
struct MenuLayout {
    MenuViewport view;
    /** The output pixel of unit 0 across and of line 0 down. */
    float origin_x, origin_y;
    /** The lines the rows may use, and the line of the help. */
    float top_line, bottom_line, help_line;
    /** The least lines of one row, more than none on a touch host. */
    float min_lines;
    size_t selected;
    MenuPart part;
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
    /** The boxes the pointer can hit: one for each row on screen, and over it one for what turns
     *  the value of a row that can be adjusted: its bar, or its value between the arrows. A tab
     * adds its two arrows and a page adds the Back hint. */
    std::vector<MoTechPointerBox> boxes(const std::vector<OptionsRow> &rows) const;
};
/** Lays out a part of the menu in an output of the given size. The canvas is centred across. A
 *  wider output leaves room at the sides, and a narrower one gives the rows the room below. */
MenuLayout menu_layout(MenuPart part, size_t selected, int width, int height,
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
    void act(PointerMenu &menu, const MoTechPointerGesture &gesture);

    std::optional<MenuViewport> view_;
    Page screen_ = Page::Video;
    size_t selection_ = 0;
    bool blocked_ = true, visible_ = false;
    MoTechPointerState state_{};
    uint64_t serial_ = 0;
};
