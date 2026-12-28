// SPDX-License-Identifier: GPL-3.0-or-later
/** Draws a mouse cursor of the menus on the GPU, once at the start of the game. The meshes and the
 *  textures of the painting are drawn on a target many times the size of the cursor, and the GPU
 *  halves it down to every size of the cursor sheet. */
#pragma once
#include "r_cursor_paint.h"
#include "sys/sys_gpu.h"
#include "sys/sys_menu_art.h"

namespace dfs::renderer {
/** The samples that a side of a cursor pixel is made from, a power of two. */
inline constexpr int kCursorSamples = 8;

/** Draws the sheet of a cursor: at rest on the left and over a button on the right, in every size
 *  of kCursorSides. An overlay takes its textures as texels, so the finished sheet is read back
 *  from the device this once. Fails fast when the device refuses. */
sys::MenuImage render_cursor(const CursorPainting &painting, int samples = kCursorSamples);
} // namespace dfs::renderer
