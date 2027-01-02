// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_text_native.h"

namespace {
/** Record offsets, sizes and limits of text/text.c. */
constexpr int kAsciiHighBit = 128;
constexpr int kAsciiMask = 127;
constexpr int kFirstGlyphCode = 32;
constexpr int kFontEntryBytes = 24;
constexpr int kFontExtraOffset = 4;
constexpr int kFontGridOffset = 8;
constexpr uint32_t kFontStrideInverseMul = 0xaaaaaaabu;
constexpr int kFontStrideShiftBits = 3;
constexpr int kGlyphCount = 96;
constexpr int kGlyphEntryBytes = 12;
constexpr int kGlyphGridColumns = 11;
constexpr int kGlyphGridEntries = 121;
constexpr int kGlyphKernOffset = 4;
constexpr int kGlyphWidthOffset = 8;
constexpr int kTextFrameBytes = 32;
constexpr int kTextHeightOffset = 4;
} // namespace

/** Selects a font and returns the index of the previous one. */
void TextUnit::textSelect() {
    auto &current = *memory<uint32_t>(globals.curfont);
    auto prev = (current - globals.fonts) * kFontStrideInverseMul;
    current = globals.fonts + arg(0) * kFontEntryBytes;
    result(static_cast<int32_t>(prev) >> kFontStrideShiftBits);
}

/** Returns the horizontal offset of a glyph including its kerning with the next glyph. */
void TextUnit::GetXOffset() {
    auto glyph = [&](uint32_t p) -> uint32_t {
        uint8_t c = *memory<uint8_t>(p);
        if (globals.ascii8to7 && (c & kAsciiHighBit)) {
            c = *memory<uint8_t>(globals.ascii8to7 + (c & kAsciiMask));
        }
        return c - kFirstGlyphCode;
    };
    auto font = word(globals.curfont);
    auto extra = word(font + kFontExtraOffset), grid = word(font + kFontGridOffset);
    auto first = glyph(arg(0));
    if (first >= kGlyphCount || !extra) {
        return result(0);
    }
    auto offset = word(extra + first * kGlyphEntryBytes + kGlyphWidthOffset);
    if (grid) {
        auto next = glyph(arg(0) + 1);
        if (next < kGlyphCount) {
            auto index =
                word(extra + first * kGlyphEntryBytes + kGlyphKernOffset) * kGlyphGridColumns +
                word(extra + next * kGlyphEntryBytes);
            if (!globals.ascii8to7 || index < kGlyphGridEntries) {
                offset += word(grid + index * kWordBytes);
            }
        }
    }
    result(offset);
}

/** Keep the font walker and variadic formatting in their guest dependencies. */
void TextUnit::textMetric(unsigned offset) {
    auto sp = getRegU32(ctx, kStackPointerRegister) - kTextFrameBytes;
    nestedCall(globals.textSize, kTextFrameBytes, {sp, sp + kWordBytes, arg(0)});
    result(word(sp + offset));
}

/** Returns the width of a text string. */
void TextUnit::textWidth() {
    textMetric(0);
}

/** Returns the height of a text string. */
void TextUnit::textHeight() {
    textMetric(kTextHeightOffset);
}

/** A text of the language in play, by its number. */
uint32_t language_text(const GuestCall &call, uint32_t key) {
    return call.word(
        call.word(call.globals.languages + kWordBytes * call.word(call.globals.language)) +
        kWordBytes * key);
}
