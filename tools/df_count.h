// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "df_elf.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace df {

/** The functions of one game unit of the program. Unlisted ones have no row in the manifest. */
struct UnitCount {
    std::string unit;
    size_t functions = 0, promoted = 0, host = 0, mapped = 0, unlisted = 0;
    uint64_t bytes = 0, promoted_bytes = 0;
};

/** One function of a game unit. */
struct UnitFunction {
    uint32_t address = 0, size = 0;
    std::string name, unit;
    /** The status of its manifest row, or empty for one without a row. */
    std::string status;
};

/**
 * Lists the functions of every game unit from the symbol table of the us-2.0 program, in the order
 * of the units file and then by address. Throws when the program has no function symbol in a game
 * unit, or a manifest row starts none of them, so that another edition is not counted.
 */
std::vector<UnitFunction> unit_functions(const std::vector<ElfSymbol> &symbols,
                                         std::string_view units, std::string_view manifest);

/** Sums the functions per unit, in the order they come in. */
std::vector<UnitCount> count_units(const std::vector<UnitFunction> &functions);

/** The counts as tab separated lines under a header, ending with a TOTAL line. */
std::string count_report(const std::vector<UnitCount> &counts);

/** The functions of one unit as the list that diag_oracle_functions reads. Throws for a unit
 *  without functions. */
std::string oracle_list(const std::vector<UnitFunction> &functions, std::string_view unit);

} // namespace df
