// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the options menu, the button prompts and the frame rate counter as ordered quads.
#include "sys/sys_display_modes.h"
#include "sys/sys_public.h"
#include "ui_public.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace sys = dfs::sys;

namespace {
constexpr int kFontFirstChar = 32;
constexpr unsigned kFontGlyphCount = 96;
constexpr int kMenuLineHeightUnits = 9;
constexpr float kGlyphAspect = 0.5f;
constexpr int kFallbackGlyphAdvance = 6;
constexpr int kFallbackGlyphSize = 5;
constexpr int kHudLeftDivisor = 40;
constexpr int kHudTopDivisor = 36;
constexpr int kHudTextDivisor = 24;
constexpr int kHudLeftMin = 12;
constexpr int kHudTopMin = 10;
constexpr int kHudTextMin = 14;
constexpr int kHudTextMax = 40;
constexpr int kHudOutlineDivisor = 16;
constexpr int kHudShadowDivisor = 10;
constexpr uint32_t kHudShadowColor = 0x00000090u;
constexpr uint32_t kHudOutlineColor = 0x000000e0u;
constexpr uint32_t kHudInkColor = 0xf4f0d8ffu;
constexpr uint32_t kHudFallbackShadow = 0x000000c0u;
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

/** The canonical font once the sink has registered its atlas, null when there is none to use. */
const dfs::ui::GameFont *ready_font(dfs::ui::QuadSink &sink) {
    const auto *font = dfs::ui::game_font();
    if (font == nullptr || !font->valid() || !sink.use_font(*font)) {
        return nullptr;
    }
    return font;
}

/** The horizontal and vertical glyph scales that make a font line a given height. */
std::pair<float, float> glyph_scales(const dfs::ui::GameFont &font, int line_height) {
    const float sy = static_cast<float>(line_height) / static_cast<float>(font.line_height);
    return {sy * kGlyphAspect, sy};
}

/** A top left corner in pixels. */
struct Corner {
    int x;
    int y;
};

/** Draws one host fallback glyph: five rows of five pixels, each a native quad. */
void draw_fallback_glyph(dfs::ui::QuadSink &sink, Corner corner, int scale, uint32_t glyph,
                         uint32_t color) {
    for (int row = 0; row < kFallbackGlyphSize; ++row) {
        for (int col = 0; col < kFallbackGlyphSize; ++col) {
            const int bit =
                kFallbackGlyphSize * kFallbackGlyphSize - 1 - (row * kFallbackGlyphSize + col);
            if ((glyph & (1u << bit)) != 0u) {
                sink.fill({corner.x + col * scale, corner.y + row * scale, scale, scale}, color);
            }
        }
    }
}

/** Draws the host fallback glyphs of a string, one after the other. */
void draw_fallback_text(dfs::ui::QuadSink &sink, Corner corner, int scale, std::string_view str,
                        uint32_t color) {
    for (const char ch : str) {
        const auto glyph = prompt_glyph(static_cast<unsigned char>(ch));
        draw_fallback_glyph(sink, corner, scale, glyph, color);
        corner.x += kFallbackGlyphAdvance * scale;
    }
}

/** Uploads the prompt icon atlas once. False when the sink cannot take it. */
bool upload_icon_atlas(dfs::ui::QuadSink &sink) {
    constexpr int columns = static_cast<int>(MenuPrompt::Back) + 1;
    constexpr int rows = static_cast<int>(InputFamily::PS2) + 1;
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    constexpr int width = columns * cell_width, height = rows * cell_height;
    constexpr size_t texel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::array<Rgba8, texel_count> pixels{};
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < columns; ++col) {
            blit_prompt(button_icon(static_cast<InputFamily>(row), static_cast<MenuPrompt>(col)),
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
void draw_cursor(dfs::ui::QuadSink &sink, MenuPoint at, int scale, uint32_t accent) {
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

void MenuRenderer::draw_canonical(GlyphPlace place, std::string_view str, uint32_t color) {
    const auto *font = ready_font(sink);
    if (font == nullptr) {
        return;
    }
    const auto [x, y, sx, sy] = place;
    float cx = static_cast<float>(x);
    for (size_t i = 0; i < str.size(); ++i) {
        const unsigned idx =
            static_cast<unsigned char>(str[i]) - static_cast<unsigned>(kFontFirstChar);
        if (idx >= kFontGlyphCount) {
            continue;
        }
        const auto &g = font->glyphs[idx];
        int adv = g.w;
        if (str[i] != ' ') {
            if (i + 1 < str.size()) {
                adv += font->kerning(str[i], str[i + 1]);
            }
            if (g.w > 0 && g.h > 0) {
                const sys::Rect src{g.x, g.y, g.w, g.h};
                const sys::Rect dst{
                    static_cast<int>(std::lround(cx)),
                    static_cast<int>(
                        std::lround(static_cast<float>(y) + static_cast<float>(g.yoff) * sy)),
                    std::max(1, static_cast<int>(std::lround(static_cast<float>(g.w) * sx))),
                    std::max(1, static_cast<int>(std::lround(static_cast<float>(g.h) * sy))),
                };
                sink.glyph(src, dst, color);
            }
        }
        cx += static_cast<float>(std::max(1, adv)) * sx;
    }
}

int MenuRenderer::measure_text(int scale, std::string_view str) {
    if (const auto *font = dfs::ui::game_font(); font != nullptr && font->valid()) {
        const auto [sx, sy] = glyph_scales(*font, kMenuLineHeightUnits * scale);
        return static_cast<int>(std::lround(static_cast<float>(font->measure_width(str)) * sx));
    }
    return static_cast<int>(str.size()) * kFallbackGlyphAdvance * scale;
}

void MenuRenderer::text(int x, int y, int scale, std::string_view str, uint32_t color) {
    if (const auto *font = ready_font(sink)) {
        const auto [sx, sy] = glyph_scales(*font, kMenuLineHeightUnits * scale);
        draw_canonical({x, y, sx, sy}, str, color);
        return;
    }
    // Fallback host glyphs for headless tests without a disc image.
    draw_fallback_text(sink, {x, y}, scale, str, color);
}

void MenuRenderer::fps_hud(sys::Size viewport, uint32_t rate) {
    if (rate == 0 || viewport.w <= 0 || viewport.h <= 0) {
        return;
    }
    const std::string label = std::to_string(rate) + " FPS";
    const int x = std::max(kHudLeftMin, viewport.w / kHudLeftDivisor);
    const int y = std::max(kHudTopMin, viewport.h / kHudTopDivisor);
    if (const auto *font = ready_font(sink)) {
        // Match TimeSplitters HUD textOutline + drop shadow proportions (1:2 vertical aspect from
        // 224p fields).
        const int target_h = std::clamp(viewport.h / kHudTextDivisor, kHudTextMin, kHudTextMax);
        const auto [sx, sy] = glyph_scales(*font, target_h);
        const int outline = std::max(1, target_h / kHudOutlineDivisor);
        const int shadow = std::max(1, target_h / kHudShadowDivisor);
        draw_canonical({x + shadow, y + shadow, sx, sy}, label, kHudShadowColor);
        draw_canonical({x - outline, y, sx, sy}, label, kHudOutlineColor);
        draw_canonical({x + outline, y, sx, sy}, label, kHudOutlineColor);
        draw_canonical({x, y - outline, sx, sy}, label, kHudOutlineColor);
        draw_canonical({x, y + outline, sx, sy}, label, kHudOutlineColor);
        draw_canonical({x, y, sx, sy}, label, kHudInkColor);
        return;
    }
    const int scale = std::max(1, viewport.h / sys::kHudReferenceHeightPixels);
    text(x + scale, y + scale, scale, label, kHudFallbackShadow);
    text(x, y, scale, label, kHudInkColor);
}

void MenuRenderer::prompts(InputFamily family, int x, int y, int scale, uint32_t color) {
    constexpr int columns = static_cast<int>(MenuPrompt::Back) + 1;
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    if (!sink.icons_ready() && !upload_icon_atlas(sink)) {
        text(x, y, scale, "MOVE  CONFIRM  BACK", color);
        return;
    }
    const bool positional = family == InputFamily::SWITCH && !sys::button_labels();
    for (int col = 0; col < columns; ++col) {
        const int icon = positional && col > 0 ? columns - col : col;
        const int icon_width = button_icon(family, static_cast<MenuPrompt>(icon)).width;
        const sys::Rect source{icon * cell_width, static_cast<int>(family) * cell_height,
                               icon_width, cell_height};
        const sys::Rect dest{x, y, icon_width * scale, cell_height * scale};
        sink.icon(source, dest);
        x += (icon_width + kPromptGap) * scale;
    }
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, InputFamily family,
                        std::optional<MenuPoint> cursor) {
    const auto style = menu.style();
    const auto rows = menu.rows();
    const int scale = layout.view.zoom, panel_width = static_cast<int>(layout.view.clip.width);
    const sys::Rect clip{layout.margin, static_cast<int>(layout.view.clip.y), panel_width,
                         static_cast<int>(layout.view.clip.height)};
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
        prompts(family, layout.left, footer_y, scale, style.accent);
    } else {
        text(layout.left, footer_y, scale, menu.error(), style.accent);
    }
    if (cursor) {
        draw_cursor(sink, *cursor, scale, style.accent);
    }
    sink.clip(nullptr);
}
