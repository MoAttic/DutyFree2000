// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
extern "C" {
#include "g_scene.h"
}

/** Named numbers of the text routines: glyph tables, frame sizes, format offsets and text keys. */
namespace {
constexpr int kAsciiHighBit = 128;
constexpr int kAsciiMask = 127;
constexpr int kFirstGlyphCode = 32;
constexpr int kFontEntryBytes = 24;
constexpr int kFontExtraOffset = 4;
constexpr int kFontGridOffset = 8;
constexpr uint32_t kFontStrideInverseMul = 0xaaaaaaabu;
constexpr int kFontStrideShiftBits = 3;
constexpr int kFormatFrameBytes = 128;
constexpr int kFormatMinutesOffset = 8;
constexpr int kFormatSecondsOffset = 16;
constexpr int kGlyphCount = 96;
constexpr int kGlyphEntryBytes = 12;
constexpr int kGlyphGridColumns = 11;
constexpr int kGlyphGridEntries = 121;
constexpr int kGlyphKernOffset = 4;
constexpr int kGlyphWidthOffset = 8;
constexpr int kHoursOffsetLocalized = 8;
constexpr int kHoursOffsetPlain = 16;
constexpr int kMinuteDisplayLimit = 100;
constexpr int kMinuteDisplayMax = 99;
constexpr int kMinutesPerHour = 60;
constexpr int kNoTimeFormatOffset = 8;
constexpr int kNoTimeTextKey = 440;
constexpr int kParamModeIndex = 18;
constexpr int kSecondsTextKey = 707;
constexpr int kTeamEntryBytes = 8;
constexpr int kTeamGameMode = 4;
constexpr int kTeamNameBytes = 16;
constexpr int kTeamNameFormatKey = 706;
constexpr int kTeamNameKeyBase = 422;
constexpr int kTextFrameBytes = 32;
constexpr int kTextHeightOffset = 4;
constexpr int kVafmtFrameBytes = 16;
} // namespace

/** Selects a font and returns the index of the previous one. */
void Call::textSelect() {
    auto &current = *memory<uint32_t>(globals.curfont);
    auto prev = (current - globals.fonts) * kFontStrideInverseMul;
    current = globals.fonts + arg(0) * kFontEntryBytes;
    result(static_cast<int32_t>(prev) >> kFontStrideShiftBits);
}

/** Returns the horizontal offset of a glyph including its kerning with the next glyph. */
void Call::GetXOffset() {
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
void Call::textMetric(unsigned offset) {
    auto sp = getRegU32(ctx, kStackPointerRegister) - kTextFrameBytes;
    nestedCall(globals.textSize, kTextFrameBytes, {sp, sp + kWordBytes, arg(0)});
    result(word(sp + offset));
}
/** Returns the width of a text string. */
void Call::textWidth() {
    textMetric(0);
}
/** Returns the height of a text string. */
void Call::textHeight() {
    textMetric(kTextHeightOffset);
}

/** Returns the display name of a team for the current game mode. */
void Call::gameGetTeamName() {
    auto team = arg(0);
    const bool has_team = team == 1 || team == 2;
    if (param(kParamModeIndex) == kTeamGameMode && has_team) {
        result(globals.languages ? languageText(kTeamNameKeyBase + team)
                                 : globals.firstTeam + kTeamNameBytes * (team - 1));
        return;
    }
    auto entry = globals.teamdata - kTeamEntryBytes + kTeamEntryBytes * team;
    if (globals.languages) {
        result(nestedCall(globals.vafmt, kVafmtFrameBytes,
                          {globals.teamFormat, languageText(kTeamNameFormatKey),
                           languageText(static_cast<uint32_t>(*memory<int16_t>(entry)))}));
    } else {
        result(nestedCall(globals.vafmt, kVafmtFrameBytes, {globals.teamFormat, word(entry)}));
    }
}
/** Formats a time for the bag tag display. */
void Call::gameFormatBagTagTime() {
    if (!arg(0)) {
        return result(globals.languages ? languageText(kNoTimeTextKey)
                                        : globals.teamFormat + kNoTimeFormatOffset);
    }
    auto t = dfs_gameTime(sarg(0), static_cast<int>(globals.frameRate));
    result(nestedCall(globals.vafmt, kVafmtFrameBytes,
                      {globals.bagFormat,
                       uint32_t(t.minutes >= kMinuteDisplayLimit ? kMinuteDisplayMax : t.minutes),
                       uint32_t(t.seconds), uint32_t(t.tenths)}));
}
/** Formats a game time as hours, minutes and seconds into the shared time string. */
void Call::gameFormatTime() {
    if (!arg(0)) {
        return result(globals.languages ? languageText(kNoTimeTextKey)
                                        : globals.teamFormat + kNoTimeFormatOffset);
    }
    auto t = dfs_gameTime(sarg(0), static_cast<int>(globals.frameRate));
    auto out = globals.timeString;
    *memory<char>(out) = 0;
    auto append = [&](std::initializer_list<uint32_t> args) {
        auto part = nestedCall(globals.vafmt, kFormatFrameBytes, args);
        nestedCall(globals.concat, kFormatFrameBytes, {out, part});
    };
    auto hours =
        globals.teamFormat + (globals.languages ? kHoursOffsetLocalized : kHoursOffsetPlain);
    if (t.hours > 0) {
        append({hours, uint32_t(t.hours)});
    }
    if (t.hours || t.minutes > 0) {
        append({hours + kFormatMinutesOffset, uint32_t(t.minutes % kMinutesPerHour)});
    }
    if (globals.languages) {
        append({hours + kFormatSecondsOffset, uint32_t(t.seconds), uint32_t(t.tenths),
                languageText(kSecondsTextKey)});
    } else {
        append({globals.bagFormat + kFormatSecondsOffset, uint32_t(t.seconds), uint32_t(t.tenths)});
    }
    result(out);
}
