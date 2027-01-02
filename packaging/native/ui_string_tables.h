// SPDX-License-Identifier: GPL-3.0-or-later
// Where the program of each edition keeps the text of its languages.
#pragma once
#include <cstdint>
#include <string_view>

namespace installer {

/** Where the program of an edition keeps the table of one language. */
struct LanguageTable {
    std::string_view edition, language;
    uint32_t address, size;
};

/** The tables of data/ui_symbols.tsv. */
inline constexpr LanguageTable kLanguageTables[] = {
#include "language_tables.inc"
};

/** The language of an edition without tables. */
inline constexpr std::string_view kUntabledLanguage = "english";

/** The folder of the text files in a pack or a mod. */
inline constexpr const char *kTextFolder = "ui/strings";

} // namespace installer
