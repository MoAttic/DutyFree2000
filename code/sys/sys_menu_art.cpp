// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_menu_art.h"
#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace dfs::sys {
namespace {
/** The source of the art and what was made from it. */
struct Store {
    MenuArtSource source;
    std::optional<MenuArt> art;
    std::map<int, std::optional<MenuImage>> cursors;
};

/** The one store of the process. */
Store &store() {
    static Store instance;
    return instance;
}

/** The base letters of U+00C0 to U+00FF, whose UTF-8 form is 0xC3 and one more byte. */
constexpr std::string_view kBaseLetters = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPs"
                                          "aaaaaaaceeeeiiiidnooooo/ouuuuypy";
constexpr unsigned kLatinLead = 0xc3u, kContinuation = 0x80u, kContinuationMask = 0xc0u;

/** True for a byte that carries on a UTF-8 character. */
bool carries_on(char ch) {
    return (static_cast<unsigned char>(ch) & kContinuationMask) == kContinuation;
}

/** True for a character every font of the disc holds. */
bool plain(char ch) {
    const int code = static_cast<unsigned char>(ch);
    return code >= kFirstLetter && code < kFirstLetter + static_cast<int>(kLetters);
}

/** The text in the characters of the fonts. */
std::string printable(std::string_view text) {
    std::string out;
    for (size_t at = 0; at < text.size(); ++at) {
        const char ch = text[at];
        if (plain(ch)) {
            out += ch;
            continue;
        }
        if (carries_on(ch)) {
            continue; // Its first byte already gave the mark.
        }
        const bool latin = static_cast<unsigned char>(ch) == kLatinLead && at + 1 < text.size() &&
                           carries_on(text[at + 1]);
        out += latin ? kBaseLetters[static_cast<unsigned char>(text[at + 1]) - kContinuation] : '?';
    }
    return out;
}

/** The letter of a character. font09 and font07 keep the percent sign in the place of the dollar
 *  sign and hold no dollar sign. */
const MenuLetter &letter_of(const MenuFont &font, MenuFace face, char ch) {
    char stored = ch;
    if (face != MenuFace::Large && ch == '%') {
        stored = '$';
    } else if (face != MenuFace::Large && ch == '$') {
        stored = '?';
    }
    return font.letters[static_cast<size_t>(stored - kFirstLetter)];
}

/** What the game adds to the width of a letter before the next one, if any. */
int spacing(const MenuFont &font, const MenuLetter &letter, const MenuLetter *next) {
    if (next == nullptr) {
        return letter.bearing;
    }
    const size_t pair = letter.row * kKernSide + next->column;
    return letter.bearing + (pair < font.kerning.size() ? font.kerning[pair] : 0);
}

/** Walks a text and calls a visitor with each letter and the next one, if any. */
template <class Visit>
void each_letter(const MenuFont &font, MenuFace face, const std::string &text, Visit &&visit) {
    for (size_t at = 0; at < text.size(); ++at) {
        const MenuLetter *next =
            at + 1 < text.size() ? &letter_of(font, face, text[at + 1]) : nullptr;
        visit(letter_of(font, face, text[at]), next);
    }
}
} // namespace

void use_menu_art(MenuArtSource source) {
    store() = {std::move(source), std::nullopt, {}};
}

const MenuArt &menu_art() {
    Store &kept = store();
    if (!kept.art) {
        if (!kept.source.art) {
            throw std::logic_error("The menus have no source for their art");
        }
        kept.art = kept.source.art();
    }
    return *kept.art;
}

const MenuImage *menu_cursor(int style) {
    Store &kept = store();
    auto at = kept.cursors.find(style);
    if (at == kept.cursors.end()) {
        if (!kept.source.cursor) {
            throw std::logic_error("The menus have no source for their cursors");
        }
        at = kept.cursors.emplace(style, kept.source.cursor(style)).first;
    }
    return at->second ? &*at->second : nullptr;
}

std::vector<PlacedLetter> menu_letters(MenuFace face, std::string_view text) {
    const MenuFont &font = menu_art().fonts[static_cast<size_t>(face)];
    std::vector<PlacedLetter> out;
    int x = 0;
    const auto place = [&](const MenuLetter &letter, const MenuLetter *next) {
        out.push_back({&letter, static_cast<float>(x)});
        // The game draws a space without the kerning that it measures it with.
        const bool space = &letter == font.letters.data();
        x += letter.width + (space ? 0 : spacing(font, letter, next));
    };
    each_letter(font, face, printable(text), place);
    return out;
}

float menu_text_width(MenuFace face, std::string_view text) {
    const MenuFont &font = menu_art().fonts[static_cast<size_t>(face)];
    int x = 0, widest = 0;
    each_letter(font, face, printable(text), [&](const MenuLetter &letter, const MenuLetter *next) {
        x += letter.width + spacing(font, letter, next);
        widest = std::max(widest, x - 1);
    });
    return static_cast<float>(widest);
}
} // namespace dfs::sys
