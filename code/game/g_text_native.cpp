// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
#include "g_scene.h"

void Call::textSelect() {
    auto &current = *memory<uint32_t>(globals.curfont);
    auto prev = (current - globals.fonts) * 0xaaaaaaabu;
    current = globals.fonts + arg(0) * 24;
    result(static_cast<int32_t>(prev) >> 3);
}

void Call::GetXOffset() {
    auto glyph = [&](uint32_t p) -> uint32_t {
        uint8_t c = *memory<uint8_t>(p);
        if (globals.ascii8to7 && (c & 128))
            c = *memory<uint8_t>(globals.ascii8to7 + (c & 127));
        return c - 32;
    };
    auto font = word(globals.curfont);
    auto extra = word(font + 4), grid = word(font + 8);
    auto first = glyph(arg(0));
    if (first >= 96 || !extra)
        return result(0);
    auto offset = word(extra + first * 12 + 8);
    if (grid) {
        auto next = glyph(arg(0) + 1);
        if (next < 96) {
            auto index = word(extra + first * 12 + 4) * 11 + word(extra + next * 12);
            if (!globals.ascii8to7 || index < 121)
                offset += word(grid + index * 4);
        }
    }
    result(offset);
}

// Keep the font walker and variadic formatting in their guest dependencies.
void Call::textMetric(unsigned offset) {
    auto sp = getRegU32(ctx, 29) - 32;
    nestedCall(globals.textSize, 32, {sp, sp + 4, arg(0)});
    result(word(sp + offset));
}
void Call::textWidth() {
    textMetric(0);
}
void Call::textHeight() {
    textMetric(4);
}

void Call::gameGetTeamName() {
    auto team = arg(0);
    if (param(18) == 4 && (team == 1 || team == 2)) {
        result(globals.languages ? languageText(422 + team) : globals.firstTeam + 16 * (team - 1));
        return;
    }
    auto entry = globals.teamdata - 8 + 8 * team;
    if (globals.languages)
        result(nestedCall(
            globals.vafmt, 16,
            {globals.teamFormat, languageText(706), languageText(*memory<int16_t>(entry))}));
    else
        result(nestedCall(globals.vafmt, 16, {globals.teamFormat, word(entry)}));
}
void Call::gameFormatBagTagTime() {
    if (!arg(0))
        return result(globals.languages ? languageText(440) : globals.teamFormat + 8);
    auto t = dfs_gameTime(arg(0), globals.frameRate);
    result(nestedCall(globals.vafmt, 16,
                      {globals.bagFormat, uint32_t(t.minutes >= 100 ? 99 : t.minutes),
                       uint32_t(t.seconds), uint32_t(t.tenths)}));
}
void Call::gameFormatTime() {
    if (!arg(0))
        return result(globals.languages ? languageText(440) : globals.teamFormat + 8);
    auto t = dfs_gameTime(arg(0), globals.frameRate);
    auto out = globals.timeString;
    *memory<char>(out) = 0;
    auto append = [&](std::initializer_list<uint32_t> args) {
        auto part = nestedCall(globals.vafmt, 128, args);
        nestedCall(globals.concat, 128, {out, part});
    };
    auto hours = globals.teamFormat + (globals.languages ? 8 : 16);
    if (t.hours > 0)
        append({hours, uint32_t(t.hours)});
    if (t.hours || t.minutes > 0)
        append({hours + 8, uint32_t(t.minutes % 60)});
    if (globals.languages)
        append({hours + 16, uint32_t(t.seconds), uint32_t(t.tenths), languageText(707)});
    else
        append({globals.bagFormat + 16, uint32_t(t.seconds), uint32_t(t.tenths)});
    result(out);
}
