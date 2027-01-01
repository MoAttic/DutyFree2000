// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_strings.h"
#include "df_elf.h"
#include "host.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace installer {
namespace fs = std::filesystem;

namespace {

/** Where the program of an edition keeps the table of one language. */
struct LanguageTable {
    std::string_view edition, language;
    uint32_t address, size;
};

/** The tables of data/ui_symbols.tsv. */
constexpr LanguageTable kTables[] = {
#include "language_tables.inc"
};

constexpr const char *kFolder = "ui/strings";
/** The language of an edition without tables. */
constexpr std::string_view kEnglish = "english";
constexpr uint32_t kPointerBytes = 4;
constexpr uint8_t kAsciiEnd = 0x80, kContinuation = 0x80, kLowBits = 0x3f, kTwoByteLead = 0xc0;
constexpr int kContinuationBits = 6;
constexpr int kIndent = 1;

/** The text of the program, one byte for each Latin-1 character, as UTF-8. */
std::string utf8(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<uint8_t>(c);
        if (byte < kAsciiEnd) {
            out += c;
        } else {
            out += static_cast<char>(kTwoByteLead | (byte >> kContinuationBits));
            out += static_cast<char>(kContinuation | (byte & kLowBits));
        }
    }
    return out;
}

fs::path file_of(const fs::path &folder, std::string_view language) {
    return folder / kFolder / (std::string(language) + ".json");
}

/** The languages that an edition has a file for. */
std::vector<std::string_view> languages_of(std::string_view edition) {
    std::vector<std::string_view> languages;
    for (const auto &table : kTables) {
        if (table.edition == edition) {
            languages.push_back(table.language);
        }
    }
    if (languages.empty()) {
        languages.push_back(kEnglish);
    }
    return languages;
}

df::Elf read_program(const fs::path &path) {
    const auto file = df::host::open_read(path);
    return df::Elf({std::istreambuf_iterator<char>(*file), std::istreambuf_iterator<char>()});
}

/** The texts of a language table in the order of their numbers. */
nlohmann::json table_texts(const df::Elf &elf, const LanguageTable &table) {
    const auto words = elf.view(table.address, table.size);
    auto texts = nlohmann::json::array();
    for (size_t at = 0; at + kPointerBytes <= words.size(); at += kPointerBytes) {
        texts.push_back(utf8(elf.string_at(df::read_u32_le(&words[at]))));
    }
    return texts;
}

/** Every text of the read-only data by its address. */
nlohmann::json data_texts(const df::Elf &elf) {
    const df::ElfSection *data = elf.section(".rodata");
    if (data == nullptr) {
        throw std::runtime_error("The program has no read-only data");
    }
    auto texts = nlohmann::json::object();
    for (const auto &[address, text] : elf.terminated_strings(*data)) {
        char key[sizeof "0x00000000"];
        std::snprintf(key, sizeof key, "0x%08x", address);
        texts[key] = utf8(text);
    }
    return texts;
}

/** The texts of one language of an edition. */
nlohmann::json texts_of(const df::Elf &elf, std::string_view edition, std::string_view language) {
    const auto *table = std::ranges::find_if(kTables, [&](const LanguageTable &one) {
        return one.edition == edition && one.language == language;
    });
    return table == std::end(kTables) ? data_texts(elf) : table_texts(elf, *table);
}

} // namespace

void write_ui_strings(const fs::path &folder, std::string_view edition, std::string_view program) {
    auto missing = languages_of(edition);
    std::erase_if(missing, [&](std::string_view language) {
        return df::host::is_file(file_of(folder, language));
    });
    if (missing.empty()) {
        return;
    }
    const df::Elf elf = read_program(folder / program);
    df::host::make_dirs(folder / kFolder);
    for (const std::string_view language : missing) {
        const nlohmann::json file = {{"language", language},
                                     {"strings", texts_of(elf, edition, language)}};
        const auto out = df::host::create(file_of(folder, language));
        *out << file.dump(kIndent) << '\n';
        out->flush();
    }
}

} // namespace installer
