// SPDX-License-Identifier: GPL-3.0-or-later
// The function counts per unit against a made up symbol table.
#include "df_count.h"
#include "dfs_check.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace {
const std::string kUnits = "# units\n"
                           "order\tpath\tstart\tend\tside\n"
                           "1\ta.c\t0x00200000\t0x00200100\tgame\n"
                           "2\tlib.c\t0x00200100\t0x00200200\tlib\n"
                           "3\tstrings.c\t\t\tgame\n"
                           "4\tb.c\t0x00200200\t0x00200300\tgame\n";
const std::string kManifest = "symbol\tunit\tus-2.0\tus-1.1\teu\tstatus\n"
                              "one\ta.c\t0x00200000\t0x0\t0x0\tpromoted\n"
                              "two\ta.c\t0x00200010\t0x0\t0x0\tmapped\n"
                              "three\tb.c\t0x00200200\t0x0\t0x0\thost\n";

df::ElfSymbol symbol(const char *name, uint32_t value, uint32_t size, uint8_t type = 2) {
    df::ElfSymbol made;
    made.name = name;
    made.value = value;
    made.size = size;
    made.type = type;
    return made;
}

const std::vector<df::ElfSymbol> kSymbols = {
    symbol("two", 0x200010, 8),     symbol("one", 0x200000, 16),
    symbol("alias", 0x200000, 16),  symbol("more", 0x200020, 4),
    symbol("table", 0x200030, 4, 1), symbol("hidden", 0x200100, 4),
    symbol("three", 0x200200, 32)};

void the_functions_of_game_units_are_counted() {
    const auto functions = df::unit_functions(kSymbols, kUnits, kManifest);
    CHECK(functions.size() == 4);
    const auto counts = df::count_units(functions);
    CHECK(counts.size() == 2);
    CHECK(counts[0].unit == "a.c" && counts[0].functions == 3 && counts[0].promoted == 1);
    CHECK(counts[0].mapped == 1 && counts[0].unlisted == 1 && counts[0].bytes == 28);
    CHECK(counts[0].promoted_bytes == 16 && counts[1].host == 1);
    CHECK(df::count_report(counts).ends_with("TOTAL\t4\t1\t1\t1\t1\t60\t16\n"));
    CHECK(df::oracle_list(functions, "b.c") == "0x00200200\tthree\n");
}

template <typename F> bool throws(F run) {
    try {
        run();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

void another_program_is_refused() {
    CHECK(throws([] { (void)df::unit_functions({}, kUnits, kManifest); }));
    CHECK(throws([] {
        (void)df::unit_functions({symbol("one", 0x200000, 16)}, kUnits, kManifest);
    }));
    CHECK(throws([] {
        (void)df::oracle_list(df::unit_functions(kSymbols, kUnits, kManifest), "c.c");
    }));
}
} // namespace

int main() {
    test_begin();
    the_functions_of_game_units_are_counted();
    another_program_is_refused();
    return test_finish();
}
