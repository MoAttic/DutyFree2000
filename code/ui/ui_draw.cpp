// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the options menu, the Back hint and the frame rate counter as ordered quads, with the
// letters and pictures of the disc and the places and colors of the pause menu of the game.
#include "client/in_pointer.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include "ui_public.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sys = dfs::sys;

namespace {
using sys::MenuFace;
using sys::MenuRect;

constexpr float kHudSafePercent = 2.5f;
constexpr float kHudTextDivisor = 27.0f;
constexpr float kHudTextMin = 14.0f;
constexpr float kHudOutlineDivisor = 16.0f;
constexpr float kHudShadowDivisor = 10.0f;
constexpr uint32_t kHudShadowColor = 0x00000090u;
constexpr uint32_t kHudOutlineColor = 0x000000e0u;
constexpr uint32_t kHudInkColor = 0xf4f0d8ffu;
/** The pause menu of the game darkens the match by half. */
constexpr uint32_t kDarkMatch = 0x00000080u;
constexpr uint32_t kBlack = 0x000000ffu;
constexpr uint32_t kInkTab = 0x00ff00ffu, kOutlineTab = 0x003000ffu;
constexpr uint32_t kInkHint = 0xa0a0a0ffu;
constexpr uint32_t kInkIdle = 0xc7c7c7ffu;
constexpr uint32_t kInkLocked = 0x6b6b6bffu;
constexpr uint32_t kOutlineFocus = 0x00009fffu;
/** The band behind the row in focus, solid so it reads on a television from a couch. */
constexpr uint32_t kFocusBand = 0x3838c8ffu;
/** A locked row in focus: still gray, and light enough to read on the band. */
constexpr uint32_t kInkLockedFocus = 0xa8a8a8ffu;
/** The green and blue of the label in focus, whose red channel flashes. */
constexpr uint32_t kInkFocusBase = 0x00efefffu;
constexpr uint32_t kArrowIdle = 0x00800061u;
constexpr uint32_t kArrowFocus = 0x00ff00ffu;
constexpr uint32_t kSliderFilled = 0x287f14ffu;
constexpr uint32_t kSliderEmpty = 0x284014ffu;
constexpr uint32_t kShade = 0x00000080u;
constexpr uint32_t kBoxFill = 0x000028ffu;
constexpr uint32_t kWhite = 0xffffffffu;
/** The period of the focus flash and of the blinking tab arrows, 128 and 64 ticks, in seconds. */
constexpr double kFieldSeconds =
    static_cast<double>(sys::kNtscFieldNs) / static_cast<double>(sys::kNsPerSecond);
constexpr double kFlashSeconds = 128.0 * kFieldSeconds, kBlinkSeconds = 64.0 * kFieldSeconds;
constexpr float kFlashRedLow = 128.0f, kFlashRedSpan = 127.0f;
constexpr float kArrowPulseLow = 0.75f, kArrowBlinkLow = 0.5f;
/** A zoombox starts at this part of its size. */
constexpr float kBoxStart = 0.1f;
/** The parts of the frame picture along one side. */
constexpr float kFrameCells = 3.0f;
/** The parts a nine slice cuts a frame into, and the one in its middle. */
constexpr size_t kNineSliceParts = 9, kMiddlePart = 4;
constexpr unsigned kAlphaMask = 0xffu;
constexpr unsigned kRedShift = 24;
constexpr int kPercentFull = 100;
/* Sizes in units across and in field lines down. */
constexpr float kOutlineAcross = 2.0f, kOutlineDown = 1.0f;
constexpr float kArrowDownLine = 4.0f;
constexpr float kSliderSide = 2.0f, kSliderEdgeLine = 1.0f;
/** The most units the picture of the Back hint takes across, and its distance from the word. */
constexpr float kIconRoom = 40.0f, kIconGap = 8.0f;
constexpr float kCursorUnits = 32.0f;
/** The support screen: the lines of its heading and footer, the places inside a link row and the
 *  edge of its plate. */
constexpr float kSupportHeadingLine = 40.0f, kSupportFooterLine = 176.0f;
constexpr float kSupportTextInset = 20.0f, kSupportLabelLine = 3.0f, kSupportHelpLine = 17.0f;
constexpr float kSupportIconInset = 55.0f, kSupportIconUnits = 24.0f, kSupportEdgeUnits = 1.5f;
/** How many strokes and how many gaps of the link sign fit along its side. */
constexpr int kStrokesPerIconSide = 8, kGapsPerIconSide = 6;
constexpr uint32_t kPlateEdge = 0xb4b4c8ffu, kPlateEdgeFocus = 0x00efefffu;
constexpr uint32_t kInkIcon = 0xc0c0e0ffu;

/** A color with its alpha cut to a part of itself. */
uint32_t faded(uint32_t rgba, float part) {
    const float alpha = static_cast<float>(rgba & kAlphaMask) * std::clamp(part, 0.0f, 1.0f);
    return (rgba & ~kAlphaMask) | static_cast<uint32_t>(std::lround(alpha));
}

/** How far the focus flash stands between its low and its high end, 0 to 1. */
float flash_at(double seconds) {
    const double phase = std::fmod(seconds, kFlashSeconds) / kFlashSeconds;
    return static_cast<float>(1.0 - std::abs(2.0 * phase - 1.0));
}

/** How bright the arrows of a tab are now. */
float blink_at(double seconds) {
    return std::fmod(seconds, kBlinkSeconds) < kBlinkSeconds / 2 ? kArrowBlinkLow : 1.0f;
}

/** Whole pixels that cover a rectangle. Neighbours share their edges, so none gap. */
sys::Rect pixel_rect(float x, float y, float w, float h) {
    const int left = static_cast<int>(std::lround(x)), top = static_cast<int>(std::lround(y));
    return {left, top, static_cast<int>(std::lround(x + w)) - left,
            static_cast<int>(std::lround(y + h)) - top};
}

/** The width of a text in units. */
float width_of(MenuFace face, std::string_view text) {
    return sys::menu_text_width(face, text);
}

/** Draws one shape of the distance field from the top left of its line, in pixels, at a scale. */
void draw_shape(dfs::ui::QuadSink &sink, const sys::MenuShape &shape, MoTechPointerPoint at,
                float scale, uint32_t color) {
    if (shape.source.w > 0.0f) {
        const MenuRect &place = shape.place;
        sink.shape(
            shape.source,
            {at.x + place.x * scale, at.y + place.y * scale, place.w * scale, place.h * scale},
            color);
    }
}

/** Uploads the prompt icon atlas once. False when the sink cannot take it. */
bool upload_icon_atlas(dfs::ui::QuadSink &sink) {
    constexpr int columns = static_cast<int>(MenuPrompt::Back) + 1;
    constexpr int rows = MOTECH_PROMPT_FAMILY_COUNT;
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    constexpr int width = columns * cell_width, height = rows * cell_height;
    constexpr size_t texel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::array<Rgba8, texel_count> pixels{};
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < columns; ++col) {
            blit_prompt(
                button_icon(static_cast<MoTechPromptFamily>(row), static_cast<MenuPrompt>(col)),
                {pixels, width, height}, col * cell_width, row * cell_height);
        }
    }
    // Rgba8 is R, G, B, A in memory, which reads as 0xAABBGGRR.
    static_assert(sizeof(Rgba8) == sizeof(uint32_t));
    std::array<uint32_t, texel_count> texels{};
    std::memcpy(texels.data(), pixels.data(), sizeof texels);
    return sink.use_icons(texels, {width, height});
}

/** What the pieces of one drawn menu share. */
struct Paint {
    MenuRenderer &r;
    const MenuLayout &layout;
    /** How much of the part is shown, and how far the focus flash stands. */
    float fade, flash;
};

/** The colors of a text and of its edge. */
struct Inks {
    uint32_t face, edge;
};

/** Where a text starts, in units across and in field lines down. */
struct Place {
    float x, line;
};

/** Draws a text with the outline of the game around it. */
void outlined(const Paint &paint, MenuFace face, Place at, std::string_view text, Inks inks) {
    const auto &layout = paint.layout;
    const int x = layout.x(at.x), y = layout.y(at.line);
    const int dx = layout.length(kOutlineAcross), dy = layout.length(kOutlineDown * menu_line);
    const float scale = layout.view.scale;
    for (const auto &[right, down] :
         {std::pair{-dx, 0}, std::pair{dx, 0}, std::pair{0, -dy}, std::pair{0, dy}}) {
        paint.r.text(face, {x + right, y + down, scale}, text, faded(inks.edge, paint.fade));
    }
    paint.r.text(face, {x, y, scale}, text, faded(inks.face, paint.fade));
}

/** Draws an outlined text around a middle. */
void centred(const Paint &paint, MenuFace face, Place middle, std::string_view text, Inks inks) {
    outlined(paint, face, {middle.x - width_of(face, text) / 2, middle.line}, text, inks);
}

/** Draws an arrow of the disc. */
void arrow(const Paint &paint, const sys::MenuShape &shape, Place at, uint32_t color) {
    const auto &layout = paint.layout;
    draw_shape(paint.r.sink, shape,
               {static_cast<float>(layout.x(at.x)), static_cast<float>(layout.y(at.line))},
               layout.view.scale, faded(color, paint.fade));
}

/** Draws the bar of a slider with its dark edge and no knob. */
void slider(const Paint &paint, const OptionsRow &row, float line) {
    const auto &layout = paint.layout;
    const int x = layout.x(menu_slider_x), y = layout.y(line + menu_slider_line);
    const int w = layout.x(menu_slider_right) - x;
    const int h = layout.y(line + menu_slider_line + menu_slider_height) - y;
    const int side = layout.length(kSliderSide), edge = layout.length(kSliderEdgeLine * menu_line);
    const int filled = w * row.level / kPercentFull;
    auto &sink = paint.r.sink;
    sink.fill({x - side, y - edge, w + 2 * side, h + 2 * edge}, faded(kShade, paint.fade));
    sink.fill({x, y, filled, h}, faded(kSliderFilled, paint.fade));
    sink.fill({x + filled, y, w - filled, h}, faded(kSliderEmpty, paint.fade));
    if (!row.enabled) {
        sink.fill({x, y, w, h}, faded(kShade, paint.fade));
    }
}

/** The text cut to a width in units, with dots where it was cut. */
std::string fitted(const std::string &text, float width) {
    if (width_of(MenuFace::Large, text) <= width) {
        return text;
    }
    std::string cut = text;
    while (!cut.empty() && width_of(MenuFace::Large, cut + "...") > width) {
        cut.pop_back();
    }
    return cut + "...";
}

/** The colors of a row label: gray when locked, and flashing with a blue edge while in focus. */
Inks label_inks(const Paint &paint, const OptionsRow &row, bool selected) {
    const auto red = static_cast<uint32_t>(kFlashRedLow + kFlashRedSpan * paint.flash);
    Inks inks{kInkIdle, kBlack};
    if (selected) {
        inks = {kInkFocusBase | (red << kRedShift), kOutlineFocus};
    }
    if (!row.enabled) {
        inks.face = selected ? kInkLockedFocus : kInkLocked;
    }
    return inks;
}

/** Draws the value of a row between its arrows, or alone over a bar. */
void draw_value(const Paint &paint, const OptionsRow &row, float line, bool selected) {
    const std::string value = fitted(row.value, menu_value_room(row));
    const uint32_t locked = selected ? kInkLockedFocus : kInkLocked;
    outlined(paint, MenuFace::Large, {menu_value_edge - width_of(MenuFace::Large, value), line},
             value, {row.enabled ? kInkIdle : locked, kBlack});
    if (!row.enabled || !row.adjustable || row.level >= 0) {
        return;
    }
    const uint32_t color =
        selected ? faded(kArrowFocus, kArrowPulseLow + (1 - kArrowPulseLow) * paint.flash)
                 : kArrowIdle;
    const sys::MenuArt &art = sys::menu_art();
    arrow(paint, art.left_arrow, {menu_left_arrow(row), line + kArrowDownLine}, color);
    arrow(paint, art.right_arrow, {menu_right_arrow_x, line + kArrowDownLine}, color);
}

/** Marks the row in focus with a band as wide as the reach of the pointer and an arrow before its
 *  label, whose left edge is given in units. */
void focus_mark(const Paint &paint, const PlacedRow &placed, float label_x) {
    const auto &layout = paint.layout;
    const bool boxed = layout.part == MenuPart::Box;
    const int left = layout.x(boxed ? menu_box_edge : menu_row_left);
    const int right = layout.x(boxed ? menu_box_width - menu_box_edge : menu_row_right);
    paint.r.sink.fill({left, placed.y, right - left, placed.height}, faded(kFocusBand, paint.fade));
    arrow(paint, sys::menu_art().right_arrow,
          {label_x - menu_arrow_width, placed.line + kArrowDownLine}, kArrowFocus);
}

/** Draws the rows of a part on screen and marks the selected one when it has the focus. */
void draw_rows(const Paint &paint, const std::vector<OptionsRow> &rows, size_t selected,
               bool has_focus) {
    const auto &layout = paint.layout;
    const float middle = (layout.part == MenuPart::Box ? menu_box_width : menu_canvas_width) / 2;
    for (const PlacedRow &placed : layout.place(rows)) {
        const OptionsRow &row = rows[placed.row];
        const bool focused = placed.row == selected;
        const Inks inks = label_inks(paint, row, focused);
        const float label_x = layout.part == MenuPart::Page
                                  ? menu_label_x
                                  : middle - width_of(MenuFace::Large, row.label) / 2;
        if (focused && has_focus) {
            focus_mark(paint, placed, label_x);
        }
        if (layout.part != MenuPart::Page) {
            centred(paint, MenuFace::Large, {middle, placed.line}, row.label, inks);
            continue;
        }
        outlined(paint, MenuFace::Large, {menu_label_x, placed.line}, row.label, inks);
        draw_value(paint, row, placed.line, focused);
        if (row.level >= 0) {
            slider(paint, row, placed.line);
        }
    }
}

/** Draws the frame of a question at a part of its size. Its corners keep their size and its sides
 *  stretch along their length alone. */
void frame(const Paint &paint, float grown) {
    const auto &layout = paint.layout;
    const MoTechViewportRect &clip = layout.view.clip;
    const float part = kBoxStart + (1.0f - kBoxStart) * grown;
    const float across = menu_box_edge * layout.view.scale;
    const float down = menu_box_edge_lines * menu_line * layout.view.scale;
    const sys::MenuImage &image = sys::menu_art().frame;
    const auto width = static_cast<float>(image.width), height = static_cast<float>(image.height);
    const float column = width / kFrameCells, row = height / kFrameCells;
    MoTechRect to[kNineSliceParts], from[kNineSliceParts];
    motech_ui_nine_slice(motech_ui_expand_rect({clip.x, clip.y, clip.w, clip.h}, part, part),
                         {across, down, across, down}, to);
    motech_ui_nine_slice({0, 0, width, height}, {column, row, column, row}, from);
    for (size_t at = 0; at < kNineSliceParts; ++at) {
        const sys::Rect dest = pixel_rect(to[at].x, to[at].y, to[at].w, to[at].h);
        if (at == kMiddlePart) {
            paint.r.sink.fill(dest, faded(kBoxFill, paint.fade));
        } else {
            paint.r.sink.picture(image, {from[at].x, from[at].y, from[at].w, from[at].h}, dest,
                                 faded(kWhite, paint.fade));
        }
    }
}

/** Draws the zoombox: its frame as it grows, then its question and answers at full size. */
void zoombox(const Paint &paint, OptionsMenu &menu) {
    frame(paint, menu.grown());
    if (menu.boxed() && menu.grown() >= 1.0f) {
        centred(paint, MenuFace::Small, {menu_box_width / 2, menu_question_line}, menu.question(),
                {kInkIdle, kBlack});
        draw_rows(paint, menu.rows(), menu.selected(), true);
    }
}

/** Draws the mouse cursor with its tip on the pointer, in the size of its sheet that is next above
 *  the size on screen. */
void draw_cursor(dfs::ui::QuadSink &sink, const DrawnCursor &cursor, float scale, bool over) {
    const float side = kCursorUnits * scale;
    int top = 0, chosen = sys::kCursorSides.front(), chosen_top = 0;
    for (const int size : sys::kCursorSides) {
        if (static_cast<float>(size) >= side) {
            chosen = size;
            chosen_top = top;
        }
        top += size;
    }
    const auto texels = static_cast<float>(chosen);
    const float column = over ? static_cast<float>(sys::kCursorSides.front()) : 0.0f;
    const float tip = side * sys::kCursorTip;
    sink.picture(*cursor.sheet, {column, static_cast<float>(chosen_top), texels, texels},
                 pixel_rect(cursor.at.x - tip, cursor.at.y - tip, side, side), kWhite);
}

/** Draws the sign of a link that opens outside the game: an open box with an arrow that leaves it.
 */
void external_link(dfs::ui::QuadSink &sink, int left, int top, int side) {
    const int stroke = std::max(1, side / kStrokesPerIconSide), half = side / 2;
    const int gap = side / kGapsPerIconSide;
    sink.fill({left, top + gap, stroke, side - gap}, kInkIcon);
    sink.fill({left, top + side - stroke, side - gap, stroke}, kInkIcon);
    sink.fill({left + side - gap - stroke, top + half, stroke, side - half}, kInkIcon);
    sink.fill({left, top + gap, half - gap, stroke}, kInkIcon);
    sink.fill({left + half, top, side - half, stroke}, kInkIcon);
    sink.fill({left + side - stroke, top, stroke, half}, kInkIcon);
    // The shaft of the arrow is a run of small squares down to the middle of the box.
    for (int step = stroke; step <= half; step += std::max(1, stroke / 2)) {
        sink.fill({left + side - stroke - step, top + step, stroke, stroke}, kInkIcon);
    }
}

/** Draws one link row of the support screen: its plate, its two lines and the sign of a link. */
void link_row(const Paint &paint, const SupportScreen &screen, size_t row) {
    const auto &layout = paint.layout;
    const SupportBox box = support_box(row);
    const bool focused = screen.selected() == row;
    const int left = layout.x(box.x), top = layout.y(box.line);
    const int width = layout.x(box.x + box.width) - left;
    const int height = layout.y(box.line + box.lines) - top;
    const int edge = std::max(1, layout.length(kSupportEdgeUnits * (focused ? 2.0f : 1.0f)));
    auto &sink = paint.r.sink;
    sink.fill({left, top, width, height}, focused ? kPlateEdgeFocus : kPlateEdge);
    sink.fill({left + edge, top + edge, width - 2 * edge, height - 2 * edge}, kBoxFill);
    const bool support = row == kSupportLink;
    const auto &copy = screen.copy();
    const OptionsRow named{support ? copy.link_label : copy.more_work_label, ""};
    const std::string url = support ? copy.support_url : copy.more_work_url;
    const float text = box.x + kSupportTextInset;
    outlined(paint, MenuFace::Large, {text, box.line + kSupportLabelLine}, named.label,
             label_inks(paint, named, focused));
    outlined(paint, MenuFace::Small, {text, box.line + kSupportHelpLine}, "Opens " + url,
             {kInkHint, kBlack});
    const int side = layout.length(kSupportIconUnits);
    external_link(sink, layout.x(box.x + box.width - kSupportIconInset), top + (height - side) / 2,
                  side);
}

/** True when a point lies on something the pointer can press. */
bool pressable(const std::vector<MoTechPointerBox> &boxes, MoTechPointerPoint at) {
    size_t found = 0;
    return motech_pointer_hit(boxes.data(), boxes.size(), at, &found) == MOTECH_OK;
}
} // namespace

void MenuRenderer::text(MenuFace face, TextAt at, std::string_view str, uint32_t color) {
    for (const sys::PlacedLetter &placed : sys::menu_letters(face, str)) {
        draw_shape(sink, placed.letter->shape,
                   {static_cast<float>(at.x) + placed.x * at.scale, static_cast<float>(at.y)},
                   at.scale, color);
    }
}

void MenuRenderer::fps_hud(sys::Size viewport, uint32_t rate, float safe_percent) {
    const auto width = static_cast<float>(viewport.w);
    const auto height = static_cast<float>(viewport.h);
    float unit = 0.0f;
    if (rate == 0 || motech_viewport_unit(width, height, &unit) != MOTECH_OK) {
        return;
    }
    const std::string label = std::to_string(rate) + " FPS";
    const float line = std::max(kHudTextMin, unit / kHudTextDivisor);
    const float scale = line / (menu_small_lines * menu_line);
    MoTechUiLayout screen{};
    motech_ui_layout_compute(&screen, width, height, std::max(safe_percent, kHudSafePercent), 0.0f);
    const MoTechRect at =
        motech_ui_anchor_rect(&screen, MOTECH_ANCHOR_TOP_LEFT,
                              {width_of(MenuFace::Small, label) * scale, line, 0.0f, 0.0f});
    // The outline and the drop shadow of the HUD text of the game.
    const int outline = std::max(1, static_cast<int>(std::lround(line / kHudOutlineDivisor)));
    const int shadow = std::max(1, static_cast<int>(std::lround(line / kHudShadowDivisor)));
    const int x = static_cast<int>(std::lround(at.x)), y = static_cast<int>(std::lround(at.y));
    text(MenuFace::Small, {x + shadow, y + shadow, scale}, label, kHudShadowColor);
    text(MenuFace::Small, {x - outline, y, scale}, label, kHudOutlineColor);
    text(MenuFace::Small, {x + outline, y, scale}, label, kHudOutlineColor);
    text(MenuFace::Small, {x, y - outline, scale}, label, kHudOutlineColor);
    text(MenuFace::Small, {x, y + outline, scale}, label, kHudOutlineColor);
    text(MenuFace::Small, {x, y, scale}, label, kHudInkColor);
}

/** Draws the Back hint of a page: the button of the input family and its word, centred. */
static void back_hint(const Paint &paint, MoTechPromptFamily family) {
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    auto &sink = paint.r.sink;
    if (!sink.icons_ready() && !upload_icon_atlas(sink)) {
        throw std::runtime_error("Cannot register the button prompts");
    }
    const auto &layout = paint.layout;
    const int texels = button_icon(family, MenuPrompt::Back).width;
    // One factor for both sides, as high as the text and no wider than its room.
    const float grow = std::min(menu_small_lines * menu_line / cell_height,
                                kIconRoom / static_cast<float>(texels));
    const float wide = grow * static_cast<float>(texels), high = grow * cell_height;
    const float left = menu_middle - (wide + kIconGap + width_of(MenuFace::Small, "Back")) / 2;
    const float above = (menu_small_lines * menu_line - high) / 2;
    sink.icon({static_cast<int>(MenuPrompt::Back) * cell_width,
               static_cast<int>(family) * cell_height, texels, cell_height},
              {layout.x(left), layout.y(menu_hint_line) + layout.length(above), layout.length(wide),
               layout.length(high)},
              faded(kWhite, paint.fade));
    outlined(paint, MenuFace::Small, {left + wide + kIconGap, menu_hint_line}, "Back",
             {kInkHint, kBlack});
}

void MenuRenderer::draw_support(const SupportScreen &screen, const MenuLayout &layout) {
    MenuLayout swiped = layout;
    swiped.origin_x += screen.slide() * static_cast<float>(layout.view.width);
    const Paint paint{*this, swiped, 1.0f, flash_at(screen.clock())};
    sink.clip(nullptr);
    const auto &copy = screen.copy();
    centred(paint, MenuFace::Large, {menu_middle, kSupportHeadingLine}, copy.heading,
            {kWhite, kBlack});
    link_row(paint, screen, kSupportLink);
    link_row(paint, screen, kSupportWork);
    const SupportBox box = support_box(kSupportContinue);
    const bool focused = screen.selected() == kSupportContinue;
    const OptionsRow named{copy.continue_label, ""};
    if (focused) {
        const int left = swiped.x(box.x), top = swiped.y(box.line);
        sink.fill(
            {left, top, swiped.x(box.x + box.width) - left, swiped.y(box.line + box.lines) - top},
            kFocusBand);
    }
    centred(paint, MenuFace::Large, {menu_middle, box.line}, named.label,
            label_inks(paint, named, focused));
    centred(paint, MenuFace::Small, {menu_middle, kSupportFooterLine}, copy.footer,
            {kInkHint, kBlack});
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
                        const std::optional<DrawnCursor> &cursor) {
    const int width = layout.view.width, height = layout.view.height;
    // A zoombox has its own layout, and the page stays drawn behind it.
    const MenuLayout page =
        menu.boxed() ? menu_layout(menu.page_part(), menu.page_selected(), width, height) : layout;
    const float flash = flash_at(menu.clock());
    const Paint chrome{*this, page, menu.opened(), flash}, paint{*this, page, menu.shown(), flash};
    sink.clip(nullptr);
    // The main menu lies on the clouds of the front end, and the pause menu on the frozen match.
    if (menu.context() != OptionsContext::Main) {
        sink.fill({0, 0, width, height}, faded(kDarkMatch, menu.opened()));
    }
    centred(chrome, MenuFace::Tab, {menu_middle, menu_tab_line}, menu.title(),
            {kInkTab, kOutlineTab});
    if (menu.page_part() == MenuPart::Page) {
        back_hint(paint, family);
    } else {
        const sys::MenuArt &art = sys::menu_art();
        const uint32_t color = faded(kArrowFocus, blink_at(menu.clock()));
        arrow(chrome, art.left_arrow, {menu_tab_left_x, menu_tab_line + kArrowDownLine}, color);
        arrow(chrome, art.right_arrow, {menu_tab_right_x, menu_tab_line + kArrowDownLine}, color);
    }
    // Behind a question the focus is in its box, so the page marks no row.
    draw_rows(paint, menu.page_rows(), menu.page_selected(), !menu.boxed());
    centred(paint, MenuFace::Small, {menu_middle, page.help_line}, menu.help(), {kInkIdle, kBlack});
    if (menu.boxed()) {
        zoombox({*this, layout, 1.0f, flash}, menu);
    } else if (menu.grown() > 0.0f) {
        const MenuLayout box = menu_layout(MenuPart::Box, 0, width, height);
        zoombox({*this, box, 1.0f, flash}, menu);
    }
    if (cursor) {
        draw_cursor(sink, *cursor, layout.view.scale,
                    pressable(layout.boxes(menu.rows()), cursor->at));
    }
}
