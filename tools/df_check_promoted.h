// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace df {

/** The texts the check reads: the manifest, the versions registry and the units file. */
struct PromotedSources {
    std::string_view manifest;
    std::string_view versions;
    std::string_view units;
};

/** How many symbols and versions a checked manifest holds, and the symbol table source. */
struct PromotedTable {
    size_t symbol_count = 0;
    size_t version_count = 0;
    std::string source;
};

/** Checks the promoted symbol manifest against the registry. Throws on the first defect. */
PromotedTable check_promoted(const PromotedSources &sources);

} // namespace df
