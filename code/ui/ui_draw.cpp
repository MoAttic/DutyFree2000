// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the options menu, the button prompts and the frame rate counter as ordered quads.
#include "client/in_pointer.h"
#include "sys/sys_public.h"
#include "ui_public.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace sys = dfs::sys;

namespace {
constexpr float kHudSafePercent = 2.5f;
constexpr float kHudTextDivisor = 27.0f;
constexpr float kHudTextMin = 14.0f;
constexpr float kHudOutlineDivisor = 16.0f;
constexpr float kHudShadowDivisor = 10.0f;
constexpr uint32_t kHudShadowColor = 0x00000090u;
constexpr uint32_t kHudOutlineColor = 0x000000e0u;
constexpr uint32_t kHudInkColor = 0xf4f0d8ffu;
/** The backdrop of the main menu: the mean colour of the PS2 wallpaper, until that is drawn. */
constexpr uint32_t kBackdropMain = 0x1d1d2effu;
/** The pause backdrop, rgba(6, 6, 14, 0.72) over the frozen game and its HUD. */
constexpr uint32_t kBackdropPause = 0x06060eb8u;
constexpr uint32_t kInkIdle = 0xc7c7c7ffu;
constexpr uint32_t kOutlineIdle = 0x282828ffu;
constexpr uint32_t kInkDisabled = 0x6b6b6bffu;
constexpr uint32_t kInkTitle = 0x80efefffu;
constexpr uint32_t kOutlineFocus = 0x00009fffu;
/** The green and blue of the focused label, whose red channel flashes. */
constexpr uint32_t kInkFocusBase = 0x00efefffu;
constexpr uint32_t kFocusBand = 0x282850ffu;
constexpr uint32_t kTitleBand = 0x000a14ffu;
constexpr uint32_t kArrowIdle = 0x00800061u;
constexpr uint32_t kArrowFocus = 0x00ff00ffu;
constexpr uint32_t kSliderFilled = 0x287f14ffu;
constexpr uint32_t kSliderEmpty = 0x284014ffu;
constexpr uint32_t kShade = 0x00000080u;
constexpr uint32_t kBoxFill = 0x000028ffu;
constexpr uint32_t kBevelLight = 0x6a6a9affu;
constexpr uint32_t kBevelMiddle = 0x45456dffu;
constexpr uint32_t kBevelDark = 0x202040ffu;
/** The period of the focus flash, in seconds. */
constexpr double kFlashSeconds = 2.56;
/** The parts a nine slice cuts a frame into. */
constexpr size_t kNineSliceParts = 9;
constexpr float kFlashRedLow = 128.0f;
constexpr float kFlashRedSpan = 127.0f;
constexpr float kArrowPulseLow = 0.75f;
/** A zoombox starts at this part of its size. */
constexpr float kBoxStart = 0.1f;
constexpr unsigned kAlphaMask = 0xffu;
constexpr unsigned kRedShift = 24;
constexpr int kPercentFull = 100;
/* Sizes in units across and in field lines down. */
constexpr float kOutlineAcross = 2.0f, kOutlineDown = 1.0f;
constexpr float kTitleLine = 10.0f, kTitleBandLine = 8.0f, kTitleBandEndLine = 29.0f;
constexpr float kTitleBandFade = 192.0f;
constexpr float kBandDownLine = 1.0f, kBandLines = 9.0f;
constexpr float kArrowDownLine = 2.0f, kArrowLines = 8.0f;
constexpr int kArrowSteps = 8;
constexpr float kSliderX = 64.0f, kSliderRight = 320.0f, kSliderDownLine = 14.0f,
                kSliderLines = 6.0f, kSliderSide = 2.0f, kSliderEdgeLine = 1.0f;
constexpr float kQuestionLine = 3.0f;
/** The most units a prompt picture takes across, clear of its word. */
constexpr float kIconRoom = 28.0f;
constexpr float kCursorCell = 2.0f;
constexpr int kCursorRows = 8;
constexpr int kCursorBodyFirst = 2;
constexpr int kCursorBodyLast = 6;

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

/** Whole pixels that cover a MoTech rectangle. Neighbours share their edges, so none gap. */
sys::Rect pixel_rect(const MoTechRect &rect) {
    const int x = static_cast<int>(std::lround(rect.x));
    const int y = static_cast<int>(std::lround(rect.y));
    return {x, y, static_cast<int>(std::lround(rect.x + rect.w)) - x,
            static_cast<int>(std::lround(rect.y + rect.h)) - y};
}

/** Throws when MoTech refuses a text, which is a mistake of this file. */
void accepted(int status) {
    if (status != MOTECH_OK) {
        throw std::logic_error(std::string("The font refused a text: ") +
                               motech_status_name(status));
    }
}

/** The em size whose lines are as high as asked, in pixels. */
float em_of_line(float height) {
    return height / motech_font_line_height(1.0f);
}

/** The width of a string at an em size, in pixels. */
float width_of(std::string_view text, float em) {
    float width = 0.0f;
    accepted(motech_font_measure(menu_printable(text).c_str(), em, &width));
    return width;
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
    /** How much of the page is shown, and how far the focus flash stands. */
    float fade, flash;
    /** How much of the chrome that pages share is shown, below 1 only while the menu leaves. */
    float chrome;
};

/** Where a string starts and the menu scale it is drawn at. */
struct TextAt {
    int x, y;
    float scale;
};

/** Draws a string with the outline of the game around it. */
void outlined(const Paint &paint, TextAt at, std::string_view text, uint32_t ink,
              uint32_t outline) {
    const int dx = paint.layout.length(kOutlineAcross);
    const int dy = paint.layout.length(kOutlineDown * menu_line);
    for (const auto &[x, y] :
         {std::pair{-dx, 0}, std::pair{dx, 0}, std::pair{0, -dy}, std::pair{0, dy}}) {
        paint.r.text(at.x + x, at.y + y, at.scale, text, faded(outline, paint.fade));
    }
    paint.r.text(at.x, at.y, at.scale, text, faded(ink, paint.fade));
}

/** A corner of a mesh at a pixel, with a 0xRRGGBBAA color. */
MoTechGpuOverlayVertex corner(int x, int y, uint32_t rgba) {
    constexpr float levels = 255.0f;
    constexpr unsigned green = 16, blue = 8;
    return {static_cast<float>(x),
            static_cast<float>(y),
            0.0f,
            0.0f,
            {static_cast<float>(rgba >> kRedShift) / levels,
             static_cast<float>((rgba >> green) & kAlphaMask) / levels,
             static_cast<float>((rgba >> blue) & kAlphaMask) / levels,
             static_cast<float>(rgba & kAlphaMask) / levels}};
}

/** One place across a shade and the color it has there. */
struct Stop {
    int x;
    uint32_t rgba;
};

/** The two heights a shade reaches and how it combines with the picture. */
struct Strip {
    int top, bottom;
    MoTechGpuOverlayBlend blend;
};

/** The corners of one stop, the indices of one cell and of one of its triangles. */
constexpr size_t kStopCorners = 2, kTriangleCorners = 3, kCellIndices = 2 * kTriangleCorners;

/** Draws a strip whose color runs from stop to stop, as one mesh. */
template <size_t N>
void shade(dfs::ui::QuadSink &sink, const std::array<Stop, N> &stops, const Strip &strip) {
    std::array<MoTechGpuOverlayVertex, kStopCorners * N> vertices{};
    std::array<uint32_t, kCellIndices *(N - 1)> indices{};
    for (size_t i = 0; i < N; ++i) {
        vertices[kStopCorners * i] = corner(stops[i].x, strip.top, stops[i].rgba);
        vertices[kStopCorners * i + 1] = corner(stops[i].x, strip.bottom, stops[i].rgba);
    }
    auto out = indices.begin();
    for (size_t i = 0; i + 1 < N; ++i) {
        // Top and bottom of this stop, then top and bottom of the next one.
        const auto top = static_cast<uint32_t>(kStopCorners * i);
        const uint32_t bottom = top + 1, next_top = bottom + 1, next_bottom = next_top + 1;
        for (const uint32_t index : {top, next_top, bottom, bottom, next_top, next_bottom}) {
            *out++ = index;
        }
    }
    sink.mesh(vertices, indices, strip.blend);
}

/** The colors of the nine parts of a frame, row by row. */
using NineColors = std::array<uint32_t, kNineSliceParts>;

/** Draws a rectangle as nine parts whose borders keep their width at every size. A part with no
 *  alpha is not drawn. */
void nine_slice(dfs::ui::QuadSink &sink, const MoTechRect &rect, const MoTechInsets &borders,
                const NineColors &colors) {
    MoTechRect parts[kNineSliceParts];
    motech_ui_nine_slice(rect, borders, parts);
    for (size_t part = 0; part < colors.size(); ++part) {
        if ((colors[part] & kAlphaMask) != 0) {
            sink.fill(pixel_rect(parts[part]), colors[part]);
        }
    }
}

/** Draws the arrow that points left or right, a triangle of columns. */
void arrow(const Paint &paint, float at, int row_y, bool left, uint32_t color) {
    const auto &layout = paint.layout;
    const float step = menu_arrow_width / kArrowSteps;
    const float middle = (kArrowDownLine + kArrowLines / 2) * menu_line * layout.view.scale;
    for (int column = 0; column < kArrowSteps; ++column) {
        const int from_tip = left ? column : kArrowSteps - 1 - column;
        const float half = kArrowLines / 2 * menu_line * layout.view.scale *
                           (static_cast<float>(from_tip) + 0.5f) / kArrowSteps;
        const int x = layout.x(at + step * static_cast<float>(column));
        const int y = row_y + static_cast<int>(std::lround(middle - half));
        const int end = row_y + static_cast<int>(std::lround(middle + half));
        paint.r.sink.fill({x, y, layout.x(at + step * static_cast<float>(column + 1)) - x, end - y},
                          faded(color, paint.fade));
    }
}

/** Draws the bar of a slider with its dark edge and no knob. */
void slider(const Paint &paint, const OptionsRow &row, int row_y) {
    const auto &layout = paint.layout;
    const int x = layout.x(kSliderX);
    const sys::Rect bar{x, row_y + layout.length(kSliderDownLine * menu_line),
                        layout.x(kSliderRight) - x, layout.length(kSliderLines * menu_line)};
    const int side = layout.length(kSliderSide), edge = layout.length(kSliderEdgeLine * menu_line);
    auto &sink = paint.r.sink;
    const MoTechRect trough{static_cast<float>(bar.x - side), static_cast<float>(bar.y - edge),
                            static_cast<float>(bar.w + 2 * side),
                            static_cast<float>(bar.h + 2 * edge)};
    const auto across = static_cast<float>(side), down = static_cast<float>(edge);
    const uint32_t shaded = faded(kShade, paint.fade);
    nine_slice(sink, trough, {across, down, across, down},
               {shaded, shaded, shaded, shaded, faded(kSliderEmpty, paint.fade), shaded, shaded,
                shaded, shaded});
    if (const int filled = bar.w * row.level / kPercentFull; filled > 0) {
        sink.fill({bar.x, bar.y, filled, bar.h}, faded(kSliderFilled, paint.fade));
    }
    if (!row.enabled) {
        sink.fill(bar, faded(kShade, paint.fade));
    }
}

/** The text cut to a width in units, with dots where it was cut. */
std::string fitted(const std::string &text, float width) {
    if (menu_text_width(text) <= width) {
        return text;
    }
    std::string cut = text;
    while (!cut.empty() && menu_text_width(cut + "...") > width) {
        cut.pop_back();
    }
    return cut + "...";
}

/** The color of a row label: greyed when disabled, else flashing while in focus. */
uint32_t label_ink(const Paint &paint, const OptionsRow &row, bool selected) {
    if (!row.enabled) {
        return kInkDisabled;
    }
    const auto red = static_cast<uint32_t>(kFlashRedLow + kFlashRedSpan * paint.flash);
    return selected ? kInkFocusBase | (red << kRedShift) : kInkIdle;
}

/** Draws one menu row: its label, its slider, its value and its arrows. */
void draw_row(const Paint &paint, const OptionsRow &row, int y, bool selected) {
    const auto &layout = paint.layout;
    const float scale = layout.view.scale;
    const uint32_t outline = selected ? kOutlineFocus : kOutlineIdle;
    const float label = layout.boxed ? menu_box_label_x : menu_label_x;
    outlined(paint, {layout.x(label), y, scale}, row.label, label_ink(paint, row, selected),
             outline);
    if (row.level >= 0) {
        slider(paint, row, y);
    }
    const std::string value = fitted(row.value, menu_value_room);
    if (!value.empty()) {
        outlined(paint, {layout.x(menu_value_edge) - paint.r.measure_text(scale, value), y, scale},
                 value, row.enabled ? kInkIdle : kInkDisabled, kOutlineIdle);
    }
    if (row.enabled && row.adjustable) {
        const uint32_t color =
            selected ? faded(kArrowFocus, kArrowPulseLow + (1 - kArrowPulseLow) * paint.flash)
                     : kArrowIdle;
        arrow(paint, menu_left_arrow(row), y, true, color);
        arrow(paint, menu_right_arrow_x, y, false, color);
    }
}

/** The middle of a row in units: of its label alone, or of the label up to the value edge. */
float row_middle(const OptionsRow &row) {
    if (row.value.empty() && row.level < 0) {
        return menu_label_x + menu_text_width(row.label) / 2;
    }
    return (menu_label_x + menu_value_edge) / 2;
}

/** The two sides a focus band reaches. */
struct Span {
    int left, right;
};

/** Adds the focus band to the picture, gone at both sides and full at the middle of the row. */
void band(const Paint &paint, Span span, int middle, int row_y) {
    const auto &layout = paint.layout;
    const int top = row_y + layout.length(kBandDownLine * menu_line);
    const uint32_t clear = faded(kFocusBand, 0.0f);
    const std::array stops{
        Stop{span.left, clear},
        Stop{std::clamp(middle, span.left, span.right), faded(kFocusBand, paint.fade)},
        Stop{span.right, clear}};
    shade(paint.r.sink, stops,
          {top, top + layout.length(kBandLines * menu_line), MOTECH_GPU_OVERLAY_BLEND_ADDITIVE});
}

/** Draws the focus band of a page over the whole screen, between two rows while it moves. */
void focus_band(const Paint &paint, const std::vector<OptionsRow> &rows,
                const std::vector<PlacedRow> &placed, float at) {
    if (placed.empty()) {
        return;
    }
    const float low = static_cast<float>(placed.front().row);
    const float high = static_cast<float>(placed.back().row);
    const float stand = std::clamp(at, low, high);
    const auto first = static_cast<size_t>(stand - low);
    const size_t next = std::min(first + 1, placed.size() - 1);
    const float part = stand - std::floor(stand);
    const float y = static_cast<float>(placed[first].y) +
                    part * static_cast<float>(placed[next].y - placed[first].y);
    const size_t row = placed[part < 0.5f ? first : next].row;
    band(paint, {0, paint.layout.view.width}, paint.layout.x(row_middle(rows[row])),
         static_cast<int>(std::lround(y)));
}

/** Draws the title band, solid from the screen edge to the column and then fading out, and the
 *  title on it. */
void title(const Paint &paint, const std::string &text) {
    const auto &layout = paint.layout;
    const int top = layout.y(kTitleBandLine), bottom = layout.y(kTitleBandEndLine);
    const int x = layout.x(0.0f);
    const uint32_t solid = faded(kTitleBand, paint.chrome);
    if (x > 0) {
        paint.r.sink.fill({0, top, x, bottom - top}, solid);
    }
    const std::array stops{Stop{x, solid}, Stop{layout.x(kTitleBandFade), faded(kTitleBand, 0.0f)}};
    shade(paint.r.sink, stops, {top, bottom, MOTECH_GPU_OVERLAY_BLEND_SOURCE_OVER});
    const float scale = layout.view.scale * menu_title_height / menu_text_height;
    outlined(paint, {layout.x(menu_title_x), layout.y(kTitleLine), scale}, text, kInkTitle,
             kOutlineFocus);
}

/** Draws the zoombox frame at a part of its size, with corners that keep their shape. */
void frame(const Paint &paint, float grown) {
    const auto &layout = paint.layout;
    const MoTechRect rest{layout.view.clip.x, layout.view.clip.y, layout.view.clip.w,
                          layout.view.clip.h};
    const float part = kBoxStart + (1.0f - kBoxStart) * grown;
    const float edge = menu_box_edge * layout.view.scale;
    static constexpr NineColors colors = {kBevelLight,  kBevelLight, kBevelMiddle,
                                          kBevelLight,  kBoxFill,    kBevelDark,
                                          kBevelMiddle, kBevelDark,  kBevelDark};
    nine_slice(paint.r.sink, motech_ui_expand_rect(rest, part, part), {edge, edge, edge, edge},
               colors);
}

/** Draws the zoombox: its frame as it grows, then its question and answers at full size. */
void zoombox(const Paint &paint, const OptionsMenu &menu, const std::vector<OptionsRow> &answers) {
    const auto &layout = paint.layout;
    frame(paint, menu.grown());
    if (menu.grown() < 1.0f) {
        return;
    }
    const float scale = layout.view.scale;
    const std::string question = menu.question();
    const int middle = layout.x(menu_box_width / 2);
    outlined(paint,
             {middle - paint.r.measure_text(scale, question) / 2, layout.y(kQuestionLine), scale},
             question, kInkTitle, kOutlineFocus);
    for (const PlacedRow &placed : layout.place(answers)) {
        const bool selected = placed.row == menu.selected();
        if (selected) {
            band(paint, {layout.x(menu_box_edge), layout.x(menu_box_width - menu_box_edge)}, middle,
                 placed.y);
        }
        draw_row(paint, answers[placed.row], placed.y, selected);
    }
}

/** Draws the pointer arrow, a staircase of quads, in the title color with a dark outline. */
void draw_cursor(dfs::ui::QuadSink &sink, MoTechPointerPoint at, int cell) {
    const int x = static_cast<int>(at.x), y = static_cast<int>(at.y);
    for (int row = 0; row < kCursorRows; ++row) {
        sink.fill({x, y + row * cell, (1 + row / 2) * cell, cell}, kOutlineFocus);
        if (row >= kCursorBodyFirst && row <= kCursorBodyLast) {
            sink.fill({x + cell, y + row * cell, std::max(1, row / 2 - 1) * cell, cell}, kInkTitle);
        }
    }
}
} // namespace

void MenuRenderer::draw_text(MoTechPointerPoint top_left, float em, std::string_view str,
                             uint32_t color) {
    const std::string shown = menu_printable(str);
    if (shown.empty()) {
        return;
    }
    std::vector<MoTechFontQuad> quads(shown.size());
    size_t count = 0;
    const MoTechFontPen pen{em, top_left.x, top_left.y + motech_font_ascent(em)};
    accepted(motech_font_layout(shown.c_str(), pen, quads.data(), quads.size(), &count));
    for (size_t i = 0; i < count; ++i) {
        sink.glyph(quads[i], color);
    }
}

int MenuRenderer::measure_text(float scale, std::string_view str) {
    return static_cast<int>(std::ceil(menu_text_width(str) * scale));
}

void MenuRenderer::text(int x, int y, float scale, std::string_view str, uint32_t color) {
    draw_text({static_cast<float>(x), static_cast<float>(y)}, em_of_line(menu_text_height * scale),
              str, color);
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
    const float em = em_of_line(line);
    MoTechUiLayout screen{};
    motech_ui_layout_compute(&screen, width, height, std::max(safe_percent, kHudSafePercent),
                             0.0f);
    const MoTechRect at = motech_ui_anchor_rect(&screen, MOTECH_ANCHOR_TOP_LEFT,
                                                {width_of(label, em), line, 0.0f, 0.0f});
    // The outline and the drop shadow of the HUD text of the game.
    const float outline = std::max(1.0f, line / kHudOutlineDivisor);
    const float shadow = std::max(1.0f, line / kHudShadowDivisor);
    draw_text({at.x + shadow, at.y + shadow}, em, label, kHudShadowColor);
    draw_text({at.x - outline, at.y}, em, label, kHudOutlineColor);
    draw_text({at.x + outline, at.y}, em, label, kHudOutlineColor);
    draw_text({at.x, at.y - outline}, em, label, kHudOutlineColor);
    draw_text({at.x, at.y + outline}, em, label, kHudOutlineColor);
    draw_text({at.x, at.y}, em, label, kHudInkColor);
}

void MenuRenderer::prompts(MoTechPromptFamily family, const MenuLayout &layout) {
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    if (!sink.icons_ready() && !upload_icon_atlas(sink)) {
        throw std::runtime_error("Cannot register the button prompts");
    }
    const float scale = layout.view.scale;
    const int y = layout.y(layout.prompt_line);
    for (const auto &[prompt, word, at, word_at] :
         {std::tuple{MenuPrompt::Back, "Back", menu_back_x, menu_back_word_x},
          std::tuple{MenuPrompt::Confirm, "Select", menu_select_x, menu_select_word_x}}) {
        const int icon_width = button_icon(family, prompt).width;
        const sys::Rect source{static_cast<int>(prompt) * cell_width,
                               static_cast<int>(family) * cell_height, icon_width, cell_height};
        // One factor for both sides, as high as the text and no wider than its room.
        const float grow =
            std::min(menu_text_height / cell_height, kIconRoom / static_cast<float>(icon_width)) *
            scale;
        const int high = static_cast<int>(std::lround(grow * cell_height));
        sink.icon(source,
                  {layout.x(at), y + (layout.length(menu_text_height) - high) / 2,
                   static_cast<int>(std::lround(grow * static_cast<float>(icon_width))), high});
        text(layout.x(word_at), y, scale, word, kInkIdle);
    }
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
                        std::optional<MoTechPointerPoint> cursor) {
    const int width = layout.view.width, height = layout.view.height;
    const float scale = layout.view.scale;
    // A zoombox has its own layout, and the page stays drawn behind it.
    const MenuLayout page =
        menu.boxed() ? menu_layout(false, menu.page_selected(), width, height) : layout;
    const float flash = flash_at(menu.clock());
    // The backdrop of the main menu and the shared chrome stay solid until the menu itself leaves.
    const float chrome = menu.open() ? 1.0f : menu.opened();
    const Paint paint{*this, page, menu.shown(), flash, chrome};
    sink.clip(nullptr);
    sink.fill({0, 0, width, height}, menu.context() == OptionsContext::Main
                                         ? faded(kBackdropMain, chrome)
                                         : faded(kBackdropPause, menu.opened()));
    const auto rows = menu.page_rows();
    const auto placed = page.place(rows);
    focus_band(paint, rows, placed, menu.band());
    title(paint, menu.title());
    for (const PlacedRow &row : placed) {
        draw_row(paint, rows[row.row], row.y, row.row == menu.page_selected());
    }
    text(page.x(menu_label_x), page.y(page.help_line), scale, menu.help(),
         faded(kInkIdle, paint.fade));
    // A closed menu takes no input, so it offers none while it leaves.
    if (menu.open()) {
        prompts(family, page);
    }
    if (menu.boxed()) {
        zoombox({*this, layout, 1.0f, flash, 1.0f}, menu, menu.rows());
    } else if (menu.grown() > 0.0f) {
        const MenuLayout box = menu_layout(true, 0, width, height);
        frame({*this, box, 1.0f, flash, 1.0f}, menu.grown());
    }
    if (cursor) {
        draw_cursor(sink, *cursor, std::max(1, static_cast<int>(std::lround(kCursorCell * scale))));
    }
}
