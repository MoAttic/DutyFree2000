// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_soft_canvas.h"

namespace dfs::sys {
static SoftCanvas g_soft_canvas;

void soft_bind(uint32_t *pixels, Size size) { g_soft_canvas.bind(pixels, size); }
void fill(Rect rect, uint32_t rgba) { g_soft_canvas.fill(rect, rgba); }
void clip(const Rect *rect) { g_soft_canvas.clip(rect); }
bool atlas_ready() { return g_soft_canvas.atlas_ready(); }
bool upload_atlas(const void *pixels, Size size) { return g_soft_canvas.upload_atlas(pixels, size); }
void draw_icon(Rect source, Rect dest) { g_soft_canvas.draw_icon(source, dest); }
bool font_ready() { return g_soft_canvas.font_ready(); }
bool upload_font(const void *pixels, Size size) { return g_soft_canvas.upload_font(pixels, size); }
void draw_glyph(Rect source, Rect dest, uint32_t rgba) { g_soft_canvas.draw_glyph(source, dest, rgba); }
bool button_labels() { return true; }
} // namespace dfs::sys
