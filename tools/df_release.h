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

/** The product name that every release file name starts with. */
inline constexpr const char *kProductName = "DutyFree2000";

/** The most commit subjects a changelog lists unless the caller asks for another count. */
inline constexpr size_t kDefaultChangelogEntries = 10;

/** The version a release tag carries. Throws when the tag is neither nightly nor a version tag. */
std::string release_version(std::string_view tag);
/** The file name of every release package by platform key. */
std::map<std::string, std::string> release_names(std::string_view tag);
/** The SHA256SUMS text for the release packages under the root. */
std::string release_checksums(const std::filesystem::path &root, std::string_view tag);
/** The release files under the root. Throws unless the set and the checksum file are exact. */
std::vector<std::filesystem::path> release_assets(const std::filesystem::path &root,
                                                  std::string_view tag);
/**
 * Checks the YARA-X receipt against the release files. It throws unless the receipt covers exactly
 * the release files, with every file clean and zero matches and zero errors.
 */
void release_verify_yarax(const std::filesystem::path &root, std::string_view tag,
                          std::string_view receipt);
/**
 * Checks the attestation receipt against the release files. It throws unless every file is
 * verified with its exact digest and a non empty attestation id.
 */
void release_verify_attestation(const std::filesystem::path &root, std::string_view tag,
                                std::string_view receipt);
/**
 * Turns commit subjects (one per line, newest first) into concise bullet lines. Keeps only feat
 * and fix subjects and drops ci, test, docs, chore scopes.
 */
std::string release_changelog(std::string_view subjects,
                              size_t max_entries = kDefaultChangelogEntries);
/**
 * The notes hold the changelog and the virus scan table. The table is plain text: backticked file
 * names, Clean badge images with no link around them, and backticked SHA-256 hashes. Both receipts
 * are verified first.
 */
std::string release_notes(const std::filesystem::path &root, std::string_view tag,
                          std::string_view yarax_receipt, std::string_view attestation_receipt,
                          std::string_view changelog = {});

/**
 * A runner starts one tool with its arguments and returns what it printed. The default runner
 * starts the real tool.
 */
using ToolRunner =
    std::function<ProcessResult(const std::vector<std::string> &, const std::filesystem::path &)>;

/**
 * Scans each release file with the YARA-X yr CLI against one rules file, and returns the YARA-X
 * receipt. Throws on a match, a scan error or a tool that fails.
 */
std::string release_scan(const std::filesystem::path &root, std::string_view tag,
                         const std::filesystem::path &rules, const ToolRunner &runner = nullptr);

/**
 * Verifies each release file with gh attestation verify against the repository, and returns the
 * attestation receipt that names the attestation id. Throws when any file does not verify.
 */
std::string release_attest(const std::filesystem::path &root, std::string_view tag,
                           std::string_view repo, std::string_view attestation_id,
                           const ToolRunner &runner = nullptr);

} // namespace df
