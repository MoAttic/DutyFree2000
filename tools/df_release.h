// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "df_recomp.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace df {

inline constexpr const char *kProductName = "DutyFree2000";

std::string release_version(std::string_view tag);
std::map<std::string, std::string> release_names(std::string_view tag);
std::string release_checksums(const std::filesystem::path &root, std::string_view tag);
std::vector<std::filesystem::path> release_assets(const std::filesystem::path &root, std::string_view tag);
void release_verify(const std::filesystem::path &root, std::string_view tag, std::string_view receipt);
// Turns commit subjects (one per line, newest first) into concise bullet lines.
// Keeps only feat and fix subjects and drops ci, test, docs, chore scopes.
std::string release_changelog(std::string_view subjects, size_t max_entries = 10);
// The notes hold the changelog and the virus scan table. The table is plain text: backticked file names, Clean badge
// images with no link around them, and backticked SHA-256 hashes.
std::string release_notes(const std::filesystem::path &root,
                          std::string_view tag,
                          std::string_view receipt,
                          std::string_view changelog = {});

using ClamRunner = std::function<ProcessResult(const std::vector<std::string> &, const std::filesystem::path &)>;
std::string release_scan(const std::filesystem::path &root, std::string_view tag, const ClamRunner &runner = nullptr);

} // namespace df
