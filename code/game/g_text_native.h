// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The guest record of one font: its glyphs from the space on, its kerning, its line height, its
 *  texture and the width of a letter in text of a fixed pitch. */
struct TextFont {
    uint32_t glyphs, kerns, grid;
    int32_t height, texture, pitch;
};

/** The guest record of one glyph: its place in the texture, its size and how far it hangs below the
 *  top of the line. */
struct TextGlyph {
    uint16_t x, y, width, height;
    int8_t drop;
    uint8_t unused;
};

/** The guest record of one accent: where it starts in the texture, its size, and the letter whose
 *  width it takes when it stands alone. */
struct TextAccent {
    uint8_t x, width, height, letter;
};

/** The size of a text in pixels. */
struct TextExtent {
    int32_t width = 0, height = 0;
};

/** The native functions of text/text.c. */
struct TextUnit : GuestCall {
    void textPreload();
    void textRestart();
    void textReset();
    void textEnd();
    void textSelect();
    void GetXOffset();
    void textOutline();
    void textPrint();
    void textWidth();
    void textHeight();
    void textSize();

    /** The font in use. */
    const TextFont &font() const;
    /** The bits of fontflags. */
    uint32_t flags() const;
    /** The shift that halves small text. */
    unsigned shrink() const;
    /** A byte of a text. */
    uint8_t code(uint32_t at) const;
    /** The letter that the font draws for a byte. */
    uint32_t letter(uint8_t byte) const;
    /** A glyph of the font in use by its letter. */
    const TextGlyph &glyph(uint32_t letter) const;
    /** The number of the accent of a byte from one on, or zero for a byte without one. */
    uint32_t accentNumber(uint8_t byte) const;
    /** The accent of a number. */
    const TextAccent &accent(uint32_t number) const;
    /** The glyph whose width a byte takes. */
    const TextGlyph &measuredGlyph(uint8_t byte) const;
    /** What the letter at a place of a text gets on top of its width, by the letter after it. */
    int32_t kerning(uint32_t at) const;
    /** The texture of the button picture that the digit after a caret names. */
    int32_t picture(uint8_t digit) const;
    /** The guest address of the name of a font file. Throws when another text stands there. */
    uint32_t fontPath(uint32_t file) const;
    /** Tells whether the level in play uses a font file. */
    bool usesFont(uint32_t file) const;
    /** The size of a text in the font in use. */
    TextExtent measure(uint32_t at) const;
    /** Draws a text at a cursor and moves the cursor behind it. */
    void print(int32_t &left, int32_t &top, uint32_t at, uint32_t colour);
    /** Draws the letter at a place of a text with its accent, and returns the place behind it. */
    int32_t printLetter(int32_t x, int32_t y, uint32_t at, uint32_t colour);
    /** Draws the accent of a byte over its letter, which is so many pixels wide. */
    void printAccent(int32_t x, int32_t y, uint8_t byte, int32_t width, uint32_t colour);
    /** Draws a button picture and returns the place behind it. */
    int32_t printPicture(int32_t x, int32_t y, uint8_t digit);
};

/** A text of the language in play, by its number. */
uint32_t language_text(const GuestCall &call, uint32_t key);
