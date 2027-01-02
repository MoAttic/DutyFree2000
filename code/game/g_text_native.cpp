// SPDX-License-Identifier: GPL-3.0-or-later
// The text of the guest: its five fonts, the size of a text and the rectangles that draw it. The
// first American release has no accents, so a byte above 127 is a letter of its own there.
#include "g_text_native.h"
#include "g_text_draw.h"
#include "sys/sys_display_modes.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>

namespace {
/** The bits of fontflags: half size, fixed pitch, no button pictures, and a dither matrix that the
 *  caller set. */
constexpr uint32_t kHalfSize = 1, kFixedPitch = 2, kNoPictures = 4, kKeepDither = 8;

/** The bytes with a base letter and an accent, and the place of a byte in their tables. */
constexpr uint8_t kAccentBit = 0x80, kAccentMask = 0x7f;

/** The layout of the guest records. */
constexpr uint32_t kFontBytes = 24, kGlyphBytes = 10, kAccentBytes = 4;
constexpr uint32_t kKernBytes = 12, kKernRowOffset = 4, kKernWidthOffset = 8;
static_assert(sizeof(TextFont) == kFontBytes && sizeof(TextGlyph) == kGlyphBytes &&
              sizeof(TextAccent) == kAccentBytes);

/** The letters that a font kerns, and the grid of steps between two of them. */
constexpr uint32_t kFirstLetter = ' ', kLetters = 96;
constexpr uint32_t kGridColumns = 11, kGridCells = kGridColumns * kGridColumns;

/** The fonts of the program. */
constexpr uint32_t kFonts = 5;
/** The font files in the order in which the program names them, with the font of each. */
struct FontFile {
    std::string_view path;
    uint32_t font;
    uint32_t early_offset; /**< Of its name behind the first one, in the first American release. */
};
constexpr std::array<FontFile, kFonts> kFontFiles = {{
    {"host0:textures/misc/font07.qpm", 1, 0},
    {"host0:textures/misc/newsfont.qpm", 2, 32},
    {"host0:textures/misc/font09.qpm", 0, 72},
    {"host0:textures/misc/squarefont.qpm", 3, 104},
    {"host0:textures/misc/itckabelfont.qpm", 4, 144},
}};
/** The places of the files in that list. */
enum FontFileIndex : uint32_t { kSmallFile, kNewsFile, kLargeFile, kSquareFile, kKabelFile };
/** The order in which each edition asks for the files, which the disc reads them in. */
constexpr std::array<uint32_t, kFonts> kLoadOrder = {kSmallFile, kNewsFile, kSquareFile, kLargeFile,
                                                     kKabelFile},
                                       kEarlyOrder = {kSmallFile, kNewsFile, kLargeFile,
                                                      kSquareFile, kKabelFile};
/** The level that leaves out the fonts of a match. */
constexpr int32_t kSmallFontLevel = 104;
/** Where a preload record holds the texture that it loaded. */
constexpr uint32_t kLoadedOffset = 20;
/** The font of the first American release after a start. The others start with the first font. */
constexpr uint32_t kEarlyFirstFont = 1;

/** The dither matrix of text. */
constexpr int32_t kTextDither = 2;

/** A font above this height takes the large accents and hangs its button pictures lower. */
constexpr int32_t kSmallFontHeight = 12;
constexpr int32_t kLargeAccentRow = 77, kSmallAccentRow = 61;
/** The accents under a letter. */
constexpr uint32_t kFirstLowAccent = 6, kLastLowAccent = 7;
constexpr int32_t kLowAccentDrop = 2, kCapitalAccentDrop = -1;
/** How far a button picture hangs below the line top of a large font, and its colour. */
constexpr int32_t kPictureDrop = 2;
constexpr uint32_t kPictureColour = 0x7f7f7f7f;

/** The steps of the narrow letters in text of a fixed pitch. */
constexpr int32_t kDotStep = 5, kSlashStep = 7, kSlashMeasure = 6, kSlashBack = 1, kOneIndent = 4;

/** How far the outline lies from a text on each side. */
constexpr int32_t kOutlineX = 2, kOutlineY = 1;

/** The step of a letter in text of a fixed pitch, and how far the letter moves before it. */
struct FixedStep {
    int32_t move, step;
};

/** The step of a letter that is drawn in text of a fixed pitch. */
FixedStep fixed_step(uint32_t letter, int32_t pitch) {
    switch (letter) {
    case '.':
    case ':':
        return {0, kDotStep};
    case '/':
        return {-kSlashBack, kSlashStep};
    case '1':
        return {kOneIndent, pitch - kOneIndent};
    default:
        return {0, pitch};
    }
}

/** The step of a byte that is measured in text of a fixed pitch. */
int32_t fixed_measure(uint8_t byte, int32_t pitch) {
    switch (byte) {
    case '.':
    case ':':
        return kDotStep;
    case '/':
        return kSlashMeasure;
    default:
        return pitch;
    }
}
} // namespace

uint32_t TextUnit::fontPath(uint32_t file) const {
    const FontFile &named = kFontFiles[file];
    const uint32_t at = globals.earlyUS ? globals.fontPaths + named.early_offset
                                        : word(globals.s_font07 + file * kWordBytes);
    if (text(at, static_cast<uint32_t>(named.path.size()) + 1) != named.path) {
        throw std::runtime_error("The program does not name the font file " +
                                 std::string(named.path));
    }
    return at;
}

bool TextUnit::usesFont(uint32_t file) const {
    const bool always = file == kSmallFile || file == kNewsFile;
    const bool late_square = file == kSquareFile && !globals.earlyUS;
    return always || late_square || sword(globals.level) != kSmallFontLevel;
}

/** Asks for the font textures of a level. */
void TextUnit::textPreload() {
    for (const uint32_t file : globals.earlyUS ? kEarlyOrder : kLoadOrder) {
        if (usesFont(file)) {
            nestedCall(globals.preloadAddTexName, 0, {fontPath(file), 0});
        }
    }
}

/** Gives the fonts the textures that were loaded and starts text over. */
void TextUnit::textRestart() {
    auto *const fonts = memory<TextFont>(globals.fonts, kFonts);
    for (uint32_t file = 0; file < kFonts; ++file) {
        if (!usesFont(file)) {
            continue;
        }
        const uint32_t loaded = nestedCall(globals.preloadGetTexName, 0, {fontPath(file)});
        if (!loaded) {
            throw std::runtime_error("No texture was loaded for " +
                                     std::string(kFontFiles[file].path));
        }
        fonts[kFontFiles[file].font].texture = sword(loaded + kLoadedOffset);
    }
    *memory<uint8_t>(globals.fontflags) = 0;
    if (globals.earlyUS) {
        slot(globals.curfont) = globals.fonts + kEarlyFirstFont * kFontBytes;
        return;
    }
    slot(globals.fontcaps_texnum) = slot(globals.fonts + kFontFiles[kSquareFile].font * kFontBytes +
                                         offsetof(TextFont, texture));
    slot(globals.curfont) = globals.fonts;
}

/** Turns the far corner of every glyph into a size once, and then starts text over. */
void TextUnit::textReset() {
    uint8_t &done = *memory<uint8_t>(globals.textdone);
    if (!done) {
        const uint32_t counts[kFonts] = {globals.h09fontentries, globals.h07fontentries,
                                         globals.newsfontentries, globals.squarefontentries,
                                         globals.itckabelfontentries};
        const auto *const fonts = memory<TextFont>(globals.fonts, kFonts);
        for (uint32_t i = 0; i < kFonts; ++i) {
            const uint32_t count = word(counts[i]);
            auto *const glyphs = memory<TextGlyph>(fonts[i].glyphs, count);
            for (uint32_t at = 0; at < count; ++at) {
                TextGlyph &glyph = glyphs[at];
                glyph.width = static_cast<uint16_t>(glyph.width + 1 - glyph.x);
                glyph.height = static_cast<uint16_t>(glyph.height + 1 - glyph.y);
            }
        }
        done = 1;
    }
    textRestart();
}

/** Ends the text of a level, which holds nothing. */
void TextUnit::textEnd() {}

/** Selects a font and returns the index of the previous one. */
void TextUnit::textSelect() {
    uint32_t &current = slot(globals.curfont);
    const auto before = static_cast<int32_t>(current - globals.fonts);
    current = globals.fonts + arg(0) * kFontBytes;
    result(before / static_cast<int32_t>(kFontBytes));
}

const TextFont &TextUnit::font() const {
    return *memory<TextFont>(word(globals.curfont));
}

uint32_t TextUnit::flags() const {
    return *memory<uint8_t>(globals.fontflags);
}

unsigned TextUnit::shrink() const {
    return flags() & kHalfSize;
}

uint8_t TextUnit::code(uint32_t at) const {
    return *memory<uint8_t>(at);
}

uint32_t TextUnit::letter(uint8_t byte) const {
    if (globals.ascii8to7 && (byte & kAccentBit)) {
        return code(globals.ascii8to7 + (byte & kAccentMask));
    }
    return byte;
}

const TextGlyph &TextUnit::glyph(uint32_t letter) const {
    return *memory<TextGlyph>(font().glyphs + (letter - kFirstLetter) * kGlyphBytes);
}

uint32_t TextUnit::accentNumber(uint8_t byte) const {
    if (globals.asciicaps && (byte & kAccentBit)) {
        return code(globals.asciicaps + (byte & kAccentMask));
    }
    return 0;
}

const TextAccent &TextUnit::accent(uint32_t number) const {
    return *memory<TextAccent>(globals.capsinfo + (number - 1) * kAccentBytes);
}

const TextGlyph &TextUnit::measuredGlyph(uint8_t byte) const {
    const uint32_t drawn = letter(byte), number = accentNumber(byte);
    return glyph(drawn == ' ' && number ? accent(number).letter : drawn);
}

int32_t TextUnit::kerning(uint32_t at) const {
    const TextFont &used = font();
    const uint32_t first = letter(code(at)) - kFirstLetter;
    if (first >= kLetters || !used.kerns) {
        return 0;
    }
    const uint32_t record = used.kerns + first * kKernBytes;
    const int32_t width = sword(record + kKernWidthOffset);
    const uint32_t next = used.grid ? letter(code(at + 1)) - kFirstLetter : kLetters;
    if (next >= kLetters) {
        return width;
    }
    const uint32_t cell =
        word(record + kKernRowOffset) * kGridColumns + word(used.kerns + next * kKernBytes);
    // The first American release reads the grid for any two letters.
    const bool held = globals.earlyUS || cell < kGridCells;
    return held ? width + sword(used.grid + cell * kWordBytes) : width;
}

/** Returns the horizontal offset of a glyph including its kerning with the next glyph. */
void TextUnit::GetXOffset() {
    result(kerning(arg(0)));
}

int32_t TextUnit::picture(uint8_t digit) const {
    return sword(globals.texnum_text_gfx + (static_cast<uint32_t>(digit) - '1') * kWordBytes);
}

TextExtent TextUnit::measure(uint32_t at) const {
    TextExtent size;
    if (!at) {
        return size;
    }
    const unsigned shift = shrink();
    const bool fixed = (flags() & kFixedPitch) != 0;
    const int32_t line = font().height >> shift;
    int32_t x = 0, top = 0;
    for (; code(at); ++at) {
        const uint8_t byte = code(at);
        int32_t bottom = 0;
        if (byte == '\n') {
            x = 0;
            top += line;
            continue;
        }
        if (byte == '`') {
            top += line >> 1;
            continue;
        }
        if (byte == '^') {
            const TextImage image = text_image(*this, picture(code(++at)));
            x += image.width >> shift;
            bottom = (image.height >> 1) >> shift;
        } else {
            const TextGlyph &shown = measuredGlyph(byte);
            x += fixed ? fixed_measure(byte, font().pitch >> shift)
                       : (shown.width + kerning(at)) >> shift;
            bottom = (shown.drop + shown.height) >> shift;
        }
        size.width = std::max(size.width, x - 1);
        size.height = std::max(size.height, top + bottom);
    }
    return size;
}

/** Writes the width and the height of a text to two guest words. */
void TextUnit::textSize() {
    const TextExtent size = measure(arg(2));
    *memory<int32_t>(arg(0)) = size.width;
    *memory<int32_t>(arg(1)) = size.height;
}

/** Returns the width of a text. */
void TextUnit::textWidth() {
    result(measure(arg(0)).width);
}

/** Returns the height of a text. */
void TextUnit::textHeight() {
    result(measure(arg(0)).height);
}

int32_t TextUnit::printPicture(int32_t x, int32_t y, uint8_t digit) {
    const unsigned shift = shrink();
    const int32_t texture = picture(digit);
    const TextImage image = text_image(*this, texture);
    const int32_t right = x + (image.width >> shift);
    if (flags() & kNoPictures) {
        return right;
    }
    const int32_t top = font().height > kSmallFontHeight ? y + kPictureDrop : y;
    text_select_texture(*this, texture);
    text_draw_quad(*this, {.x0 = x,
                           .y0 = top,
                           .x1 = right,
                           .y1 = top + (image.height >> (shift + 1)),
                           .u1 = image.width,
                           .v1 = image.height,
                           .colour = kPictureColour});
    text_select_texture(*this, font().texture);
    return right;
}

void TextUnit::printAccent(int32_t x, int32_t y, uint8_t byte, int32_t width, uint32_t colour) {
    const uint32_t number = accentNumber(byte);
    if (!number || !word(globals.language)) {
        return;
    }
    const unsigned shift = shrink();
    const TextAccent &mark = accent(number);
    const uint32_t under = letter(byte);
    const bool capital = under >= 'A' && under <= 'Z';
    int32_t drop = capital ? kCapitalAccentDrop : 1 >> shift;
    if (number == kFirstLowAccent || number == kLastLowAccent) {
        drop = kLowAccentDrop;
    }
    const int32_t left = x + (width - mark.width) / 2, top = y + drop;
    const int32_t row = font().height > kSmallFontHeight ? kLargeAccentRow : kSmallAccentRow;
    const int32_t accents = sword(globals.fontcaps_texnum);
    const bool other = font().texture != accents;
    if (other) {
        text_select_texture(*this, accents);
    }
    text_draw_quad(*this, {.x0 = left,
                           .y0 = top,
                           .x1 = left + (mark.width >> shift),
                           .y1 = top + (mark.height >> shift),
                           .u0 = mark.x,
                           .v0 = row,
                           .u1 = mark.x + mark.width,
                           .v1 = row + mark.height,
                           .colour = colour});
    if (other) {
        text_select_texture(*this, font().texture);
    }
}

int32_t TextUnit::printLetter(int32_t x, int32_t y, uint32_t at, uint32_t colour) {
    const uint8_t byte = code(at);
    const uint32_t drawn = letter(byte);
    const unsigned shift = shrink();
    const bool fixed = (flags() & kFixedPitch) != 0;
    const int32_t pitch = font().pitch >> shift;
    const TextGlyph &shown = glyph(drawn);
    int32_t step = 0;
    if (drawn != ' ') {
        step = (shown.width + kerning(at)) >> shift;
        if (fixed) {
            const FixedStep narrow = fixed_step(drawn, pitch);
            x += narrow.move;
            step = narrow.step;
        }
        text_draw_quad(*this, {.x0 = x,
                               .y0 = y + (shown.drop >> shift),
                               .x1 = x + (shown.width >> shift),
                               .y1 = y + ((shown.drop + shown.height) >> shift),
                               .u0 = shown.x,
                               .v0 = shown.y,
                               .u1 = shown.x + shown.width,
                               .v1 = shown.y + shown.height - 1,
                               .colour = colour});
    } else if (fixed && byte == ' ') {
        step = pitch;
    } else {
        // An accent alone is as wide as the letter that it names.
        step = measuredGlyph(byte).width >> shift;
    }
    printAccent(x, y, byte, step, colour);
    return x + step;
}

void TextUnit::print(int32_t &left, int32_t &top, uint32_t at, uint32_t colour) {
    if (!at) {
        return;
    }
    const bool dithers = (flags() & kKeepDither) == 0;
    const int32_t dither = dithers ? text_set_dither(*this, kTextDither) : 0;
    const int32_t depth = text_set_depth(*this, 0);
    const auto bottom = static_cast<int32_t>(globals.screenHeight);
    text_select_texture(*this, font().texture);
    int32_t x = left, y = top;
    for (; code(at); ++at) {
        const uint8_t byte = code(at);
        if (byte == '\n') {
            x = left;
            y += font().height >> shrink();
            continue;
        }
        if (x >= dfs::sys::kConsoleFrameWidth || y >= bottom) {
            break;
        }
        x = byte == '^' ? printPicture(x, y, code(++at)) : printLetter(x, y, at, colour);
    }
    left = x;
    top = y;
    if (dithers) {
        text_set_dither(*this, dither);
    }
    text_set_depth(*this, depth);
}

/** Draws a text at a cursor and moves the cursor behind it. */
void TextUnit::textPrint() {
    print(*memory<int32_t>(arg(0)), *memory<int32_t>(arg(1)), arg(2), arg(kArg3));
}

/** Draws a text over an outline: four times around its place in the outline colour and then once in
 *  its own. Only the last one shows the button pictures. */
void TextUnit::textOutline() {
    const int32_t x = sarg(0), y = sarg(1);
    const uint32_t at = arg(2), colour = arg(kArg3), outline = arg(kArg4);
    uint8_t &bits = *memory<uint8_t>(globals.fontflags);
    const int32_t dither = text_set_dither(*this, kTextDither);
    const auto draw = [&](int32_t left, int32_t top, uint32_t with) { print(left, top, at, with); };
    bits = static_cast<uint8_t>(bits | kNoPictures | kKeepDither);
    draw(x - kOutlineX, y, outline);
    draw(x, y - kOutlineY, outline);
    draw(x + kOutlineX, y, outline);
    draw(x, y + kOutlineY, outline);
    bits = static_cast<uint8_t>(bits & ~kNoPictures);
    draw(x, y, colour);
    text_set_dither(*this, dither);
    bits = static_cast<uint8_t>(bits & ~kKeepDither);
}

/** A text of the language in play, by its number. */
uint32_t language_text(const GuestCall &call, uint32_t key) {
    return call.word(
        call.word(call.globals.languages + kWordBytes * call.word(call.globals.language)) +
        kWordBytes * key);
}
