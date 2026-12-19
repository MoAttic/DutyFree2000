// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys/sys_public.h"
#include "ui_public.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace sys = dfs::sys;

namespace {

// The canonical font once the sink has registered its atlas, null when there is no font from the
// disc or the sink cannot use it.
const dfs::ui::GameFont *ready_font(dfs::ui::QuadSink &sink) {
    const auto *font = dfs::ui::game_font();
    if (!font || !font->valid() || !sink.use_font(*font))
        return nullptr;
    return font;
}

} // namespace

void MenuRenderer::draw_canonical(int x, int y, float sx, float sy, std::string_view str,
                                  uint32_t color) {
    const auto *font = ready_font(sink);
    if (!font)
        return;
    float cx = float(x);
    for (size_t i = 0; i < str.size(); ++i) {
        const unsigned idx = static_cast<unsigned char>(str[i]) - 32u;
        if (idx >= 96u)
            continue;
        const auto &g = font->glyphs[idx];
        int adv = g.w;
        if (str[i] != ' ') {
            if (i + 1 < str.size())
                adv += font->kerning(str[i], str[i + 1]);
            if (g.w > 0 && g.h > 0) {
                const sys::Rect src{g.x, g.y, g.w, g.h};
                const sys::Rect dst{
                    int(std::lround(cx)),
                    int(std::lround(float(y) + float(g.yoff) * sy)),
                    std::max(1, int(std::lround(float(g.w) * sx))),
                    std::max(1, int(std::lround(float(g.h) * sy))),
                };
                sink.glyph(src, dst, color);
            }
        }
        cx += float(std::max(1, adv)) * sx;
    }
}

int MenuRenderer::measure_text(int scale, std::string_view str) {
    if (const auto *font = dfs::ui::game_font(); font && font->valid()) {
        const float sy = float(9 * scale) / float(font->line_height);
        const float sx = sy * 0.5f;
        return int(std::lround(float(font->measure_width(str)) * sx));
    }
    return int(str.size()) * 6 * scale;
}

void MenuRenderer::text(int x, int y, int scale, std::string_view str, uint32_t color) {
    if (const auto *font = ready_font(sink)) {
        const float sy = float(9 * scale) / float(font->line_height);
        const float sx = sy * 0.5f;
        draw_canonical(x, y, sx, sy, str, color);
        return;
    }
    // Fallback host glyphs for headless tests without a disc image. Five rows of five pixels, each
    // a native quad.
    for (unsigned char c : str) {
        const auto glyph = prompt_glyph(c);
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 5; ++col)
                if (glyph & (1u << (24 - row * 5 - col)))
                    sink.fill({x + col * scale, y + row * scale, scale, scale}, color);
        x += 6 * scale;
    }
}

void MenuRenderer::fps_hud(sys::Size viewport, uint32_t rate) {
    if (rate == 0 || viewport.w <= 0 || viewport.h <= 0)
        return;
    const std::string label = std::to_string(rate) + " FPS";
    const int x = std::max(12, viewport.w / 40);
    const int y = std::max(10, viewport.h / 36);
    if (const auto *font = ready_font(sink)) {
        // Match TimeSplitters HUD textOutline + drop shadow proportions (1:2 vertical aspect from
        // 224p fields).
        const int target_h = std::clamp(viewport.h / 24, 14, 40);
        const float sy = float(target_h) / float(font->line_height);
        const float sx = sy * 0.5f;
        const int outline = std::max(1, target_h / 16);
        const int shadow = std::max(1, target_h / 10);
        draw_canonical(x + shadow, y + shadow, sx, sy, label, 0x00000090u);
        draw_canonical(x - outline, y, sx, sy, label, 0x000000e0u);
        draw_canonical(x + outline, y, sx, sy, label, 0x000000e0u);
        draw_canonical(x, y - outline, sx, sy, label, 0x000000e0u);
        draw_canonical(x, y + outline, sx, sy, label, 0x000000e0u);
        draw_canonical(x, y, sx, sy, label, 0xf4f0d8ffu);
        return;
    }
    const int scale = std::max(1, viewport.h / 240);
    text(x + scale, y + scale, scale, label, 0x000000c0u);
    text(x, y, scale, label, 0xf4f0d8ffu);
}

void MenuRenderer::prompts(InputFamily family, int x, int y, int scale, uint32_t color) {
    constexpr int columns = int(MenuPrompt::Back) + 1;
    constexpr int rows = int(InputFamily::PS2) + 1;
    constexpr int cell_width = PromptImage::max_width, cell_height = PromptImage::height;
    constexpr int width = columns * cell_width, height = rows * cell_height;
    if (!sink.icons_ready()) {
        std::array<Rgba8, width * height> pixels{};
        for (int row = 0; row < rows; ++row)
            for (int col = 0; col < columns; ++col)
                blit_prompt(button_icon(InputFamily(row), MenuPrompt(col)), pixels, width, height,
                            col * cell_width, row * cell_height);
        // Rgba8 is R, G, B, A in memory, which reads as 0xAABBGGRR.
        static_assert(sizeof(Rgba8) == sizeof(uint32_t));
        std::array<uint32_t, width * height> texels;
        std::memcpy(texels.data(), pixels.data(), sizeof texels);
        if (!sink.use_icons(texels, {width, height})) {
            text(x, y, scale, "MOVE  CONFIRM  BACK", color);
            return;
        }
    }
    const bool positional = family == InputFamily::SWITCH && !sys::button_labels();
    for (int col = 0; col < columns; ++col) {
        const int icon = positional && col > 0 ? columns - col : col;
        const int icon_width = button_icon(family, MenuPrompt(icon)).width;
        const sys::Rect source{icon * cell_width, int(family) * cell_height, icon_width,
                               cell_height};
        const sys::Rect dest{x, y, icon_width * scale, cell_height * scale};
        sink.icon(source, dest);
        x += (icon_width + 4) * scale;
    }
}

void MenuRenderer::draw(OptionsMenu &menu, const MenuLayout &layout, InputFamily family,
                        std::optional<MenuPoint> cursor) {
    const auto style = menu.style();
    const auto rows = menu.rows();
    const auto &[view, margin, left, top, line, visible, first] = layout;
    const int scale = view.zoom, panel_width = int(view.clip.width);
    const sys::Rect clip{margin, int(view.clip.y), panel_width, int(view.clip.height)};
    sink.clip(&clip);
    sink.fill(clip, style.panel);
    text(left, clip.y + 8 * scale, scale * 2, menu.title(), style.accent);
    const int count = std::min(visible, int(rows.size()) - first);
    for (int offset = 0; offset < count; ++offset) {
        int index = first + offset;
        int y = top + offset * line;
        bool selected = size_t(index) == menu.selected();
        if (selected)
            sink.fill({left - 4 * scale, y - 2 * scale, panel_width - 16 * scale, line},
                      style.accent);
        const uint32_t ink = !rows[index].enabled ? 0x9b9b9bff : selected ? 0x10141aff : 0xffffffff;
        const auto &row = rows[index];
        text(left, y, scale, row.label, ink);
        const bool arrows = row.enabled && row.adjustable &&
                            layout.value_right() - layout.value_left() >= 24 * scale;
        if (arrows) {
            text(layout.value_left(), y, scale, "<", ink);
            text(layout.value_right(), y, scale, ">", ink);
        }
        const int end =
            arrows ? layout.value_right() - 3 * scale : margin + panel_width - 12 * scale;
        const int avail = std::max(0, end - layout.value_left() - 7 * scale);
        std::string value = row.value;
        while (!value.empty() && measure_text(scale, value) > avail)
            value.pop_back();
        text(end - measure_text(scale, value), y, scale, value, ink);
    }
    const int footer_y = clip.y + clip.h - 15 * scale;
    if (menu.error().empty()) {
        prompts(family, left, footer_y, scale, style.accent);
    } else {
        text(left, footer_y, scale, menu.error(), style.accent);
    }
    if (cursor) {
        const int x = int(cursor->x), y = int(cursor->y);
        for (int row = 0; row < 8; ++row) {
            sink.fill({x, y + row * scale, (1 + row / 2) * scale, scale}, 0x10141aff);
            if (row >= 2 && row <= 6)
                sink.fill({x + scale, y + row * scale, std::max(1, row / 2 - 1) * scale, scale},
                          style.accent);
        }
    }
    sink.clip(nullptr);
}
