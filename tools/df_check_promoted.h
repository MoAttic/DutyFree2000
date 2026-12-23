// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace df {

/** How many symbols and versions a checked manifest holds. */
struct PromotedSummary {
    size_t symbol_count = 0;
    size_t version_count = 0;
};

/**
 * Checks the promoted symbol manifest against the versions registry and the units file of the data
 * folder, and writes the symbol table source to the emit path when one is given. Throws on the
 * first defect of the manifest.
 */
PromotedSummary
check_and_emit_promoted(const std::filesystem::path &manifest_path,
                        const std::filesystem::path &data_dir,
                        const std::optional<std::filesystem::path> &emit_path = std::nullopt);

} // namespace df
