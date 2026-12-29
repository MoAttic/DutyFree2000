// SPDX-License-Identifier: GPL-3.0-or-later
// The picture of the MoTech extraction screen in the look of this game: what a report of the
// extraction says on it, the look it swaps to, what counts as a press and the pixels of a frame.
#pragma once
#include "install.h"
#include "level/menu_textures.h"
#include <SDL3/SDL_events.h>
#include <cstdint>
#include <vector>
extern "C" {
#include <motech/extract_screen.h>
}

namespace dfs::intake {

/** The id the screen holds for the font of the disc. */
inline constexpr uint32_t kGameFontId = 1;

/** The hint and help font of the game, font07, read from the disc of the player. */
struct GameFont {
    /** The texture of the font with full alpha at 255. */
    dfs::sys::MenuImage sheet;
    df::level::LetterTable letters;
};

/** A picture of 0xAABBGGRR pixels, row 0 on top. */
struct Canvas {
    int width = 0, height = 0;
    std::vector<uint32_t> pixels;
};

/** The look the screen swaps to once the font is read. */
MoTechExtractTheme game_theme();

/** A report of the extraction as the screen takes it. It points into the report. */
MoTechExtractProgress to_progress(const installer::Report &report);

/** Tells whether an event is the press of a button, a key, the mouse or the glass. */
bool is_press(const SDL_Event &event);

/**
 * Draws a frame into a canvas of its size. The font is read only for a frame that asks for the
 * font of the game, so it may be null for one in the built in font. Throws std::logic_error for a
 * frame that asks for a font that is not there.
 */
void paint(const MoTechExtractFrame &frame, const GameFont *font, Canvas &canvas);

} // namespace dfs::intake
