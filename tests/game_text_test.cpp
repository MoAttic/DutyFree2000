// SPDX-License-Identifier: GPL-3.0-or-later
// The text files of a pack and of the mods over the text of a made up program in guest memory.
#include "boot/game_text.h"
#include "df_elf.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "ui_string_tables.h"
#include <algorithm>
#include <cstring>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using dfs::test::fake_disk;

namespace {
const fs::path kFolder = "/packs/eu", kMods = "/user/mods";
/** Where the made up texts of the disc stand. */
constexpr uint32_t kQuit = 0x00300000, kPlay = 0x00300010;
constexpr size_t kRamBytes = 0x00400000;

const installer::LanguageTable &english() {
    return *std::ranges::find_if(installer::kLanguageTables, [](const auto &table) {
        return table.edition == "us-2.0" && table.language == "english";
    });
}

void put_u32(std::string &bytes, size_t at, uint32_t value) {
    for (size_t i = 0; i < 4; ++i) {
        bytes[at + i] = static_cast<char>(value >> (8 * i));
    }
}

/** A program whose one section is read-only data that holds "Quit" and "Play". */
df::Elf program() {
    constexpr uint32_t kHeader = 52, kSection = 40;
    const std::string data("Quit\0\0\0\0\0\0\0\0\0\0\0\0Play\0", 21);
    const std::string names("\0.rodata\0", 9);
    std::string elf(kHeader, '\0');
    elf.replace(0, 7,
                "\x7f"
                "ELF\x01\x01\x01");
    elf += data + names;
    const auto sections = static_cast<uint32_t>(elf.size());
    std::string table(3 * kSection, '\0');
    const auto section = [&table](size_t index, uint32_t name, uint32_t type, uint32_t address,
                                  uint32_t offset, size_t size) {
        const size_t at = index * kSection;
        put_u32(table, at, name);
        put_u32(table, at + 4, type);
        put_u32(table, at + 12, address);
        put_u32(table, at + 16, offset);
        put_u32(table, at + 20, static_cast<uint32_t>(size));
    };
    section(1, 1, 1, kQuit, kHeader, data.size());
    section(2, 0, 3, 0, static_cast<uint32_t>(kHeader + data.size()), names.size());
    elf += table;
    put_u32(elf, 32, sections);
    elf[46] = kSection;
    elf[48] = 3;
    elf[50] = 2;
    return df::Elf(std::vector<uint8_t>(elf.begin(), elf.end()));
}

/** Guest memory with the two texts and an English table whose first two entries name them. */
std::vector<uint8_t> memory() {
    std::vector<uint8_t> ram(kRamBytes);
    std::memcpy(&ram[kQuit], "Quit", 4);
    std::memcpy(&ram[kPlay], "Play", 4);
    const uint32_t entries[] = {kQuit, kPlay};
    std::memcpy(&ram[english().address], entries, sizeof entries);
    return ram;
}

/** The text that an entry of the English table names. */
std::string entry(const std::vector<uint8_t> &ram, size_t number) {
    uint32_t at = 0;
    std::memcpy(&at, &ram[english().address + 4 * number], sizeof at);
    return at == 0 ? std::string() : std::string(reinterpret_cast<const char *>(&ram[at]));
}

/** The file of the table with these first two texts. */
std::string table_file(const std::string &first, const std::string &second) {
    std::vector<std::string> texts(english().size / 4);
    texts[0] = first;
    texts[1] = second;
    return nlohmann::json{{"language", "english"}, {"strings", texts}}.dump();
}

std::string address_file(const std::string &quit, const std::string &play) {
    return nlohmann::json{{"language", "english"},
                          {"strings", {{"0x00300000", quit}, {"0x00300010", play}}}}
        .dump();
}

void new_disk() {
    fake_disk().clear();
    fake_disk().put(kFolder / "pack.json",
                    R"({"game":"dutyfree2000","edition":"us-2.0","sha256":"0"})");
}

void put_mod(const std::string &name, const std::string &file) {
    fake_disk().put(kMods / name / "mod.json", "{\"name\":\"" + name + "\"}");
    fake_disk().put(kMods / name / "ui/strings/english.json", file);
}

void install(std::vector<uint8_t> &ram, const char *edition = "us-2.0") {
    dfs::text::install(kFolder, dfs::load_mods(kMods, ""), edition, program(), ram);
}

bool refused(const char *edition = "us-2.0") {
    auto ram = memory();
    try {
        install(ram, edition);
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

void the_text_of_the_disc_stays_without_a_change() {
    new_disk();
    auto ram = memory();
    install(ram);
    CHECK(ram == memory() && dfs::text::rules().empty());
    fake_disk().put(kFolder / "ui/strings/english.json", table_file("Quit", "Play"));
    install(ram);
    CHECK(ram == memory() && dfs::text::rules().empty());
}

void an_edited_file_of_the_pack_shows() {
    new_disk();
    fake_disk().put(kFolder / "ui/strings/english.json",
                    table_file("Leave the game", "Caf\xc3\xa9"));
    auto ram = memory();
    install(ram);
    CHECK(entry(ram, 0) == "Leave the game" && entry(ram, 1) == "Caf\xe9" && entry(ram, 2).empty());
    // The text of the disc stays where it is for what else names it.
    CHECK(std::memcmp(&ram[kQuit], "Quit", 5) == 0);
    CHECK(!dfs::text::rules().empty());
}

void the_layers_lie_over_each_other() {
    new_disk();
    fake_disk().put(kFolder / "ui/strings/english.json", table_file("pack", "Play"));
    fake_disk().put(kFolder / "expansions/more/ui/strings/english.json",
                    table_file("expansion", "Play"));
    auto ram = memory();
    install(ram);
    CHECK(entry(ram, 0) == "expansion");
    const std::string expansion = dfs::text::rules();
    put_mod("alpha", table_file("alpha", "Play"));
    put_mod("beta", table_file("beta", "Play"));
    ram = memory();
    install(ram);
    CHECK(entry(ram, 0) == "beta" && entry(ram, 1) == "Play");
    CHECK(dfs::text::rules() != expansion);
}

void a_file_that_is_not_the_programs_is_refused() {
    for (const std::string &bad :
         {std::string("edited"), std::string(R"({"language":"english","strings":["one"]})"),
          table_file("\xe2\x82\xac", "Play"), table_file(std::string(1, '\0'), "Play"),
          address_file("Quit", "Play")}) {
        new_disk();
        put_mod("alpha", bad);
        CHECK(refused());
    }
}

void the_edition_without_tables_is_written_in_place() {
    new_disk();
    fake_disk().put(kFolder / "ui/strings/english.json", address_file("Quit", "Go"));
    auto ram = memory();
    install(ram, "us-1.1");
    CHECK(std::memcmp(&ram[kPlay], "Go\0\0", 5) == 0 && std::memcmp(&ram[kQuit], "Quit", 5) == 0);
    put_mod("alpha", address_file("End", "Play"));
    ram = memory();
    install(ram, "us-1.1");
    CHECK(std::memcmp(&ram[kQuit], "End\0", 5) == 0 && std::memcmp(&ram[kPlay], "Play", 5) == 0);
    put_mod("alpha", address_file("Leave", "Play"));
    CHECK(refused("us-1.1"));
    put_mod("alpha", R"({"language":"english","strings":{"0x00300000":"Quit"}})");
    CHECK(refused("us-1.1"));
}

} // namespace

int main() {
    test_begin();
    the_text_of_the_disc_stays_without_a_change();
    an_edited_file_of_the_pack_shows();
    the_layers_lie_over_each_other();
    a_file_that_is_not_the_programs_is_refused();
    the_edition_without_tables_is_written_in_place();
    return test_finish();
}
