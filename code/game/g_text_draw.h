// SPDX-License-Identifier: GPL-3.0-or-later
// The part of the draw list of the guest that text writes: textured rectangles and the modes around
// them. The packets have the shape that em/dl.c gives them, so the GS sees the same text.
#pragma once
#include "g_guest.h"

/** One rectangle of a texture on the screen. The corners are in pixels and the texture corners in
 *  texels. The colour is red, green, blue and alpha from the high byte down. */
struct TextQuad {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int32_t u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    uint32_t colour = 0;
};

/** The size of a loaded texture in texels. */
struct TextImage {
    int32_t width = 0, height = 0;
};

/** Changes the dither matrix of what follows and returns the one before. Minus one changes
 *  nothing. */
int32_t text_set_dither(GuestCall &call, int32_t matrix);
/** Changes the depth mode of what follows and returns the one before. Minus one changes nothing. */
int32_t text_set_depth(GuestCall &call, int32_t mode);
/** Makes a loaded texture the current one. A slot below zero is the first. */
void text_select_texture(GuestCall &call, int32_t texture);
/** Draws a rectangle of the current texture. The depth mode MUST be 0, as text sets it. */
void text_draw_quad(GuestCall &call, const TextQuad &quad);
/** The size of a texture in the current buffer. */
TextImage text_image(const GuestCall &call, int32_t texture);
