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
#include <utility>
#include <vector>

namespace sys = dfs::sys;

namespace {
constexpr int kMenuLineHeightUnits = 9;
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
constexpr double kFlashSeconds = 128.0 / 60.0;
constexpr float kFlashRedLow = 128.0f;
constexpr float kFlashRedSpan = 127.0f;
constexpr float kArrowPulseLow = 0.75f;
/** A zoombox starts at this part of its size. */
constexpr float kBoxStart = 0.1f;
constexpr unsigned kAlphaMask = 0xffu;
constexpr unsigned kRedShift = 24;
constexpr int kStrips = 32;
constexpr int kPercentFull = 100;
/* Sizes in menu units. */
constexpr int kPromptGap = 4;
constexpr int kPromptStep = 56;
constexpr int kTitleTop = 8;
constexpr int kTitleBandTop = 6;
constexpr int kTitleBandHigh = 22;
constexpr int kTitleFade = 102;
constexpr int kBandTop = 2;
constexpr int kArrowSteps = 5;
constexpr int kValueInset = 4;
constexpr int kValueGap = 8;
constexpr int kSliderLeft = 10;
constexpr int kSliderRight = 26;
constexpr int kSliderTop = 2;
constexpr int kSliderHigh = 5;
constexpr int kBevel = 4;
constexpr int kQuestionTop = 10;
constexpr int kCursorRows = 8;
constexpr int kCursorBodyFirst = 2;
constexpr int kCursorBodyLast = 6;
constexpr float kHudSafePercent = 2.5f;
constexpr float kHudTextDivisor = 27.0f;
constexpr float kHudTextMin = 14.0f;
constexpr float kHudOutlineDivisor = 16.0f;
constexpr float kHudShadowDivisor = 10.0f;
constexpr uint32_t kHudShadowColor = 0x00000090u;
constexpr uint32_t kHudOutlineColor = 0x000000e0u;
constexpr uint32_t kHudInkColor = 0xf4f0d8ffu;
constexpr int kMenuLineHeightUnits = 9;

/** A color with its alpha cut to a part of itself. */
constexpr uint32_t faded(uint32_t rgba, float part) {
    const float alpha = static_cast<float>(rgba & kAlphaMask) * std::clamp(part, 0.0f, 1.0f);
    return (rgba & ~kAlphaMask) | static_cast<uint32_t>(alpha + 0.5f);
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

/** The text with every character that the font lacks shown as a question mark. */
std::string printable(std::string_view text) {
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

/** The width of a string at an em size, in pixels. */
float width_of(std::string_view text, float em) {
    float width = 0.0f;
    accepted(motech_font_measure(printable(text).c_str(), em, &width));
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
    int zoom;
    /** How much of the page is shown, and how far the focus flash stands. */
    float fade, flash;
};

/** Where a string starts and the menu scale it is drawn at. */
struct TextAt {
    int x, y, scale;
};

/** Draws a string with the outline of the game around it. */
void outlined(const Paint &paint, TextAt at, std::string_view text, uint32_t ink,
              uint32_t outline) {
    const int scale = at.scale, step = paint.zoom;
    for (const auto &[dx, dy] :
         {std::pair{-step, 0}, std::pair{step, 0}, std::pair{0, -step}, std::pair{0, step}}) {
        paint.r.text(at.x + dx, at.y + dy, scale, text, faded(outline, paint.fade));
    }
    paint.r.text(at.x, at.y, scale, text, faded(ink, paint.fade));
}

/** Draws the arrow that points left or right, a triangle of one unit columns. */
void arrow(const Paint &paint, int x, int y, bool left, uint32_t color) {
    const int z = paint.zoom;
    for (int column = 0; column < kArrowSteps; ++column) {
        const int inset = left ? kArrowSteps - 1 - column : column;
        paint.r.sink.fill({x + column * z, y + inset * z, z, (2 * (kArrowSteps - inset) - 1) * z},
                          faded(color, paint.fade));
    }
}

/** Draws the bar of a slider with its dark edge and no knob. */
void slider(const Paint &paint, const OptionsRow &row, int y) {
    const int z = paint.zoom;
    const int x = paint.layout.value_left() + kSliderLeft * z;
    const int width = std::max(0, paint.layout.value_right() - kSliderRight * z - x);
    const sys::Rect bar{x, y + kSliderTop * z, width, kSliderHigh * z};
    auto &sink = paint.r.sink;
    sink.fill({bar.x - z, bar.y - z, bar.w + 2 * z, bar.h + 2 * z}, faded(kShade, paint.fade));
    sink.fill(bar, faded(kSliderEmpty, paint.fade));
    sink.fill({bar.x, bar.y, bar.w * row.level / kPercentFull, bar.h},
              faded(kSliderFilled, paint.fade));
    if (!row.enabled) {
        sink.fill(bar, faded(kShade, paint.fade));
    }
}

/** The text cut to a width, with dots where it was cut. */
std::string fitted(const Paint &paint, const std::string &text, int width) {
    if (paint.r.measure_text(paint.zoom, text) <= width) {
        return text;
    }
    std::string cut = text;
    while (!cut.empty() && paint.r.measure_text(paint.zoom, cut + "...") > width) {
        cut.pop_back();
    }
    return cut + "...";
}

/** Draws one menu row: its label, its slider, its value and its arrows. */
void draw_row(const Paint &paint, const OptionsRow &row, int y, bool selected) {
    const int z = paint.zoom;
    const auto red = static_cast<uint32_t>(kFlashRedLow + kFlashRedSpan * paint.flash);
    const uint32_t label_ink = !row.enabled ? kInkDisabled
                               : selected   ? kInkFocusBase | (red << kRedShift)
                                            : kInkIdle;
    const uint32_t outline = selected ? kOutlineFocus : kOutlineIdle;
    outlined(paint, {paint.layout.left, y, z}, row.label, label_ink, outline);
    if (row.level >= 0) {
        slider(paint, row, y);
    }
    const int end = paint.layout.value_right() - kValueInset * z;
    const std::string value =
        fitted(paint, row.value, end - paint.layout.value_left() - kValueGap * z);
    outlined(paint, {end - paint.r.measure_text(z, value), y, z}, value,
             row.enabled ? kInkIdle : kInkDisabled, kOutlineIdle);
    if (row.enabled && row.adjustable) {
        const uint32_t color =
            selected ? faded(kArrowFocus, kArrowPulseLow + (1 - kArrowPulseLow) * paint.flash)
                     : kArrowIdle;
        arrow(paint, paint.layout.value_left(), y, true, color);
        arrow(paint, paint.layout.value_right(), y, false, color);
    }
}

/** Draws the focus band over the whole screen, brightest at the middle of the row. */
void focus_band(const Paint &paint, float row) {
    const auto &layout = paint.layout;
    const int width = layout.view.width;
    const float position = row - static_cast<float>(layout.first);
    const int y = layout.top +
                  static_cast<int>(std::lround(position * static_cast<float>(layout.line))) -
                  kBandTop * paint.zoom;
    const float middle = std::clamp(static_cast<float>(layout.left + layout.value_right()) / 2,
                                    1.0f, std::max(1.0f, static_cast<float>(width - 1)));
    for (int strip = 0; strip < kStrips; ++strip) {
        const int x0 = width * strip / kStrips, x1 = width * (strip + 1) / kStrips;
        const float centre = static_cast<float>(x0 + x1) / 2;
        const float part = centre < middle ? centre / middle
                                           : (static_cast<float>(width) - centre) /
                                                 (static_cast<float>(width) - middle);
        paint.r.sink.fill({x0, y, x1 - x0, layout.line}, faded(kFocusBand, part * paint.fade));
    }
}

/** Draws the title band, solid from the screen edge to the column and then fading out, and the
 *  title on it. */
void title(const Paint &paint, const std::string &text) {
    const int z = paint.zoom, x = paint.layout.margin;
    const int top = kTitleBandTop * z, high = kTitleBandHigh * z;
    auto &sink = paint.r.sink;
    sink.fill({0, top, x, high}, kTitleBand);
    for (int strip = 0; strip < kStrips; ++strip) {
        const int x0 = kTitleFade * z * strip / kStrips;
        const int x1 = kTitleFade * z * (strip + 1) / kStrips;
        const float part = 1.0f - static_cast<float>(strip) / kStrips;
        sink.fill({x + x0, top, x1 - x0, high}, faded(kTitleBand, part));
    }
    outlined(paint, {paint.layout.left, kTitleTop * z, z * 2}, text, kInkTitle, kOutlineFocus);
}

/** Draws the zoombox frame: nine parts whose corners keep their shape at every size. */
void frame(const Paint &paint, const MoTechRect &rect) {
    const auto edge = static_cast<float>(kBevel * paint.zoom);
    MoTechRect parts[9];
    motech_ui_nine_slice(rect, {edge, edge, edge, edge}, parts);
    static constexpr std::array<uint32_t, 9> colors = {kBevelLight,  kBevelLight, kBevelMiddle,
                                                       kBevelLight,  kBoxFill,    kBevelDark,
                                                       kBevelMiddle, kBevelDark,  kBevelDark};
    for (size_t part = 0; part < colors.size(); ++part) {
        paint.r.sink.fill(pixel_rect(parts[part]), colors[part]);
    }
}

/** Draws the zoombox: its frame as it grows, then its question and answers at full size. */
void zoombox(const Paint &paint, const OptionsMenu &menu, const std::vector<OptionsRow> &answers) {
    const auto &layout = paint.layout;
    const MoTechRect rest{layout.view.clip.x, layout.view.clip.y, layout.view.clip.w,
                          layout.view.clip.h};
    const float part = kBoxStart + (1.0f - kBoxStart) * menu.grown();
    frame(paint, motech_ui_expand_rect(rest, part, part));
    if (menu.grown() < 1.0f) {
        return;
    }
    const int z = paint.zoom;
    const std::string question = menu.question();
    const int width = static_cast<int>(rest.w);
    outlined(paint,
             {layout.margin + (width - paint.r.measure_text(z, question)) / 2,
              static_cast<int>(rest.y) + kQuestionTop * z, z},
             question, kInkTitle, kOutlineFocus);
    for (size_t row = 0; row < answers.size(); ++row) {
        const int y = layout.top + static_cast<int>(row) * layout.line;
        const bool selected = row == menu.selected();
        if (selected) {
            paint.r.sink.fill(
                {layout.margin + kBevel * z, y - kBandTop * z, width - 2 * kBevel * z, layout.line},
                kFocusBand);
        }
        draw_row(paint, answers[row], y, selected);
    }
}

/** Draws the pointer arrow, a staircase of quads, in the title color with a dark outline. */
void draw_cursor(dfs::ui::QuadSink &sink, MoTechPointerPoint at, int scale) {
    const int x = static_cast<int>(at.x), y = static_cast<int>(at.y);
    for (int row = 0; row < kCursorRows; ++row) {
        sink.fill({x, y + row * scale, (1 + row / 2) * scale, scale}, kOutlineFocus);
        if (row >= kCursorBodyFirst && row <= kCursorBodyLast) {
            sink.fill({x + scale, y + row * scale, std::max(1, row / 2 - 1) * scale, scale},
                      kInkTitle);
        }
    }
}
} // namespace

void MenuRenderer::draw_text(MoTechPointerPoint top_left, float em, std::string_view str,
                             uint32_t color) {
    const std::string shown = printable(str);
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

int MenuRenderer::measure_text(int scale, std::string_view str) {
    const float em = em_of_line(static_cast<float>(kMenuLineHeightUnits * scale));
    return static_cast<int>(std::ceil(width_of(str, em)));
}

void MenuRenderer::text(int x, int y, int scale, std::string_view str, uint32_t color) {
    draw_text({static_cast<float>(x), static_cast<float>(y)},
              em_of_line(static_cast<float>(kMenuLineHeightUnits * scale)), str, color);
}

void MenuRenderer::fps_hud(sys::Size viewport, uint32_t rate) {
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
    motech_ui_layout_compute(&screen, width, height, kHudSafePercent, 0.0f);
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

void MenuRenderer::prompts(MoTechPromptFamily family, int x, int y, int scale) {
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    if (!sink.icons_ready() && !upload_icon_atlas(sink)) {
        throw std::runtime_error("Cannot register the button prompts");
    }
    for (const auto &[prompt, word] :
         {std::pair{MenuPrompt::Back, "Back"}, std::pair{MenuPrompt::Confirm, "Select"}}) {
        const int icon_width = button_icon(family, prompt).width;
        const sys::Rect source{static_cast<int>(prompt) * cell_width,
                               static_cast<int>(family) * cell_height, icon_width, cell_height};
        sink.icon(source, {x, y, icon_width * scale, cell_height * scale});
        text(x + (icon_width + kPromptGap) * scale, y, scale, word, kInkIdle);
        x += kPromptStep * scale;
    }
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
                        std::optional<MoTechPointerPoint> cursor) {
    const int width = layout.view.width, height = layout.view.height, z = layout.view.zoom;
    // A zoombox has its own layout, and the page stays drawn behind it.
    const MenuLayout page =
        menu.boxed() ? menu_layout(false, menu.page_selected(), width, height) : layout;
    const float flash = flash_at(menu.clock());
    const Paint paint{*this, page, z, menu.shown(), flash};
    sink.clip(nullptr);
    sink.fill({0, 0, width, height}, menu.context() == OptionsContext::Main
                                         ? kBackdropMain
                                         : faded(kBackdropPause, menu.opened()));
    const auto rows = menu.page_rows();
    focus_band(paint, menu.band());
    title(paint, menu.title());
    const int count = std::min(page.visible, static_cast<int>(rows.size()) - page.first);
    for (int offset = 0; offset < count; ++offset) {
        const size_t index = static_cast<size_t>(page.first) + static_cast<size_t>(offset);
        draw_row(paint, rows[index], page.top + offset * page.line, index == menu.page_selected());
    }
    const std::string help = menu.help();
    text(page.left, page.footer - page.line, z, help, faded(kInkIdle, paint.fade));
    prompts(family, page.left, page.footer, z);
    if (menu.boxed()) {
        zoombox({*this, layout, z, 1.0f, flash}, menu, menu.rows());
    }
    if (cursor) {
        draw_cursor(sink, *cursor, z);
    }
}
