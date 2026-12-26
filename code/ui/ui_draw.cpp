// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the options menu, the button prompts and the frame rate counter as ordered quads.
#include "sys/sys_public.h"
#include "ui_public.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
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
constexpr uint32_t kInkDisabled = 0x9b9b9bffu;
constexpr uint32_t kInkSelected = 0x10141affu;
constexpr uint32_t kInkNormal = 0xffffffffu;
constexpr int kPromptGap = 4;
constexpr int kTitleTop = 8;
constexpr int kHighlightLeft = 4;
constexpr int kHighlightTop = 2;
constexpr int kHighlightRightTrim = 16;
constexpr int kArrowMinWidth = 24;
constexpr int kArrowValueInset = 3;
constexpr int kValueRightInset = 12;
constexpr int kValueLeftInset = 7;
constexpr int kFooterUp = 15;
constexpr int kCursorRows = 8;
constexpr int kCursorBodyFirst = 2;
constexpr int kCursorBodyLast = 6;

/** The row geometry and ink shared by the pieces of one drawn menu row. */
struct RowPaint {
    int scale;
    int y;
    int panel_width;
    uint32_t ink;
    uint32_t accent;
    bool selected;
};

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

/** Draws the pointer arrow, a staircase of quads, with its body in the accent color. */
void draw_cursor(dfs::ui::QuadSink &sink, MoTechPointerPoint at, int scale, uint32_t accent) {
    const int x = static_cast<int>(at.x), y = static_cast<int>(at.y);
    for (int row = 0; row < kCursorRows; ++row) {
        sink.fill({x, y + row * scale, (1 + row / 2) * scale, scale}, kInkSelected);
        if (row >= kCursorBodyFirst && row <= kCursorBodyLast) {
            sink.fill({x + scale, y + row * scale, std::max(1, row / 2 - 1) * scale, scale},
                      accent);
        }
    }
}

/** Draws one menu row: its highlight, label, value arrows and the value cut to fit. */
void draw_row(MenuRenderer &r, const OptionsRow &row, const MenuLayout &layout,
              const RowPaint &paint) {
    const int scale = paint.scale;
    if (paint.selected) {
        r.sink.fill({layout.left - kHighlightLeft * scale, paint.y - kHighlightTop * scale,
                     paint.panel_width - kHighlightRightTrim * scale, layout.line},
                    paint.accent);
    }
    r.text(layout.left, paint.y, scale, row.label, paint.ink);
    const bool arrows = row.enabled && row.adjustable &&
                        layout.value_right() - layout.value_left() >= kArrowMinWidth * scale;
    if (arrows) {
        r.text(layout.value_left(), paint.y, scale, "<", paint.ink);
        r.text(layout.value_right(), paint.y, scale, ">", paint.ink);
    }
    const int end = arrows ? layout.value_right() - kArrowValueInset * scale
                           : layout.margin + paint.panel_width - kValueRightInset * scale;
    const int avail = std::max(0, end - layout.value_left() - kValueLeftInset * scale);
    std::string value = row.value;
    while (!value.empty() && r.measure_text(scale, value) > avail) {
        value.pop_back();
    }
    r.text(end - r.measure_text(scale, value), paint.y, scale, value, paint.ink);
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
    constexpr int columns = static_cast<int>(MenuPrompt::Back) + 1;
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    if (!sink.icons_ready() && !upload_icon_atlas(sink)) {
        throw std::runtime_error("Cannot register the button prompts");
    }
    for (int col = 0; col < columns; ++col) {
        const int icon_width = button_icon(family, static_cast<MenuPrompt>(col)).width;
        const sys::Rect source{col * cell_width, static_cast<int>(family) * cell_height, icon_width,
                               cell_height};
        const sys::Rect dest{x, y, icon_width * scale, cell_height * scale};
        sink.icon(source, dest);
        x += (icon_width + kPromptGap) * scale;
    }
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, MoTechPromptFamily family,
                        std::optional<MoTechPointerPoint> cursor) {
    const auto style = menu.style();
    const auto rows = menu.rows();
    const int scale = layout.view.zoom, panel_width = static_cast<int>(layout.view.clip.w);
    const sys::Rect clip{layout.margin, static_cast<int>(layout.view.clip.y), panel_width,
                         static_cast<int>(layout.view.clip.h)};
    sink.clip(&clip);
    sink.fill(clip, style.panel);
    text(layout.left, clip.y + kTitleTop * scale, scale * 2, menu.title(), style.accent);
    const int count = std::min(layout.visible, static_cast<int>(rows.size()) - layout.first);
    for (int offset = 0; offset < count; ++offset) {
        const size_t index = static_cast<size_t>(layout.first) + static_cast<size_t>(offset);
        const bool selected = index == menu.selected();
        const OptionsRow &row = rows[index];
        const uint32_t ink = !row.enabled ? kInkDisabled : selected ? kInkSelected : kInkNormal;
        draw_row(
            *this, row, layout,
            {scale, layout.top + offset * layout.line, panel_width, ink, style.accent, selected});
    }
    const int footer_y = clip.y + clip.h - kFooterUp * scale;
    if (menu.error().empty()) {
        prompts(family, layout.left, footer_y, scale);
    } else {
        text(layout.left, footer_y, scale, menu.error(), style.accent);
    }
    if (cursor) {
        draw_cursor(sink, *cursor, scale, style.accent);
    }
    sink.clip(nullptr);
}
