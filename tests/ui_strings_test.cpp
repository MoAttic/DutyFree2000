// SPDX-License-Identifier: GPL-3.0-or-later
// The text files under ui/strings, from a made up program held in memory.
#include "dfs_check.h"
#include "fakes/fake_host.h"
#include "ui_strings.h"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

/** Where the loaded segment of the program lies, which holds the language tables of both releases
 *  that have them. */
constexpr uint32_t kBase = 0x00310000, kBytes = 0xA000;
constexpr uint32_t kHeaderBytes = 52, kSegmentBytes = 32, kSectionBytes = 40;
constexpr uint32_t kDataStart = kHeaderBytes + kSegmentBytes;
/** The tables of USA v2.00, from data/ui_symbols.tsv. */
constexpr uint32_t kEnglishTable = 0x00313750, kFrenchTable = 0x00314AC8;
constexpr size_t kTexts = 0x1378 / 4;

void put_u32(std::string &out, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out[at + i] = static_cast<char>(value >> (8 * i));
    }
}

/** A program of one segment, which is also its read-only data section. */
std::string program(const std::string &data) {
    const std::string names("\0.rodata\0.shstrtab\0", 19);
    const uint32_t names_at = kDataStart + static_cast<uint32_t>(data.size());
    const uint32_t sections_at = names_at + static_cast<uint32_t>(names.size());
    std::string elf(kDataStart, '\0');
    elf.replace(0, 7, "\x7f\x45LF\1\1\1", 7);
    put_u32(elf, 28, kHeaderBytes);
    put_u32(elf, 32, sections_at);
    elf[42] = static_cast<char>(kSegmentBytes);
    elf[44] = 1;
    elf[46] = static_cast<char>(kSectionBytes);
    elf[48] = 3;
    elf[50] = 2;
    put_u32(elf, kHeaderBytes, 1);
    put_u32(elf, kHeaderBytes + 4, kDataStart);
    put_u32(elf, kHeaderBytes + 8, kBase);
    put_u32(elf, kHeaderBytes + 16, static_cast<uint32_t>(data.size()));
    put_u32(elf, kHeaderBytes + 20, static_cast<uint32_t>(data.size()));
    elf += data + names;
    std::string sections(3 * kSectionBytes, '\0');
    const auto section = [&sections](uint32_t index, uint32_t name, uint32_t address,
                                     uint32_t offset, size_t size) {
        const size_t at = index * kSectionBytes;
        put_u32(sections, at, name);
        put_u32(sections, at + 12, address);
        put_u32(sections, at + 16, offset);
        put_u32(sections, at + 20, static_cast<uint32_t>(size));
    };
    section(1, 1, kBase, kDataStart, data.size());
    section(2, 9, 0, names_at, names.size());
    return elf + sections;
}

nlohmann::json read(const fs::path &path) {
    return nlohmann::json::parse(fake_disk().text(path));
}

template <class Call> bool refused(Call &&call) {
    try {
        call();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

void each_language_of_a_table_edition_gets_its_file() {
    fake_disk().clear();
    std::string data(kBytes, '\0');
    data.replace(1, 13, "Single Player");
    data.replace(32, 4, "Caf\xe9");
    put_u32(data, kEnglishTable - kBase, kBase + 1);
    put_u32(data, kFrenchTable - kBase + 4, kBase + 32);
    fake_disk().put("/pack/SLUS_200.90", program(data));
    installer::write_ui_strings("/pack", "us-2.0", "SLUS_200.90");
    for (const char *language : {"english", "french", "italian", "german", "spanish"}) {
        const auto file = read("/pack/ui/strings/" + std::string(language) + ".json");
        CHECK(file.at("language") == language);
        CHECK(file.at("strings").size() == kTexts);
    }
    const auto english = read("/pack/ui/strings/english.json").at("strings");
    CHECK(english.at(0) == "Single Player" && english.at(1) == "");
    CHECK(read("/pack/ui/strings/french.json").at("strings").at(1) == "Caf\xc3\xa9");

    // An edited file stays, and one that is gone comes back.
    fake_disk().put("/pack/ui/strings/english.json", "edited");
    fake_disk().files.erase("/pack/ui/strings/french.json");
    installer::write_ui_strings("/pack", "us-2.0", "SLUS_200.90");
    CHECK(fake_disk().text("/pack/ui/strings/english.json") == "edited");
    CHECK(read("/pack/ui/strings/french.json").at("strings").at(1) == "Caf\xc3\xa9");
    // A whole folder reads no program.
    fake_disk().files.erase("/pack/SLUS_200.90");
    installer::write_ui_strings("/pack", "us-2.0", "SLUS_200.90");
}

void the_edition_without_tables_names_its_texts_by_address() {
    fake_disk().clear();
    const std::string data("\0Options\0\x01\0Quit\0", 16);
    fake_disk().put("/pack/SLUS_200.90", program(data));
    installer::write_ui_strings("/pack", "us-1.1", "SLUS_200.90");
    const auto strings = read("/pack/ui/strings/english.json").at("strings");
    CHECK(strings.size() == 2);
    CHECK(strings.at("0x00310001") == "Options" && strings.at("0x0031000b") == "Quit");
    CHECK(!fake_disk().has("/pack/ui/strings/french.json"));
}

void a_program_without_its_text_is_refused() {
    fake_disk().clear();
    fake_disk().put("/pack/SLUS_200.90", "not a program");
    CHECK(refused([] { installer::write_ui_strings("/pack", "us-2.0", "SLUS_200.90"); }));
    // A program that ends before the tables.
    fake_disk().put("/pack/SLUS_200.90", program("short"));
    CHECK(refused([] { installer::write_ui_strings("/pack", "us-2.0", "SLUS_200.90"); }));
    CHECK(!fake_disk().has("/pack/ui/strings/english.json"));
}

} // namespace

int main() {
    test_begin();
    each_language_of_a_table_edition_gets_its_file();
    the_edition_without_tables_names_its_texts_by_address();
    a_program_without_its_text_is_refused();
    return test_finish();
}
