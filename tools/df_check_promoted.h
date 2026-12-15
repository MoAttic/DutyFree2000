// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace df {

struct PromotedSummary {
    size_t symbol_count = 0;
    size_t version_count = 0;
};

PromotedSummary check_and_emit_promoted(const std::filesystem::path &manifest_path,
                                        const std::filesystem::path &data_dir,
                                        const std::optional<std::filesystem::path> &emit_path = std::nullopt);

} // namespace df
