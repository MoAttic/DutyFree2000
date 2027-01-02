// SPDX-License-Identifier: GPL-3.0-or-later
// One directory entry of a memory card, which fills the data of a page, and the paths that name
// entries.
#pragma once
#include "sys_mc_bytes.h"
#include <cstddef>
#include <string>
#include <string_view>

namespace dfs::sys::mc {
/** Offsets in a directory entry page, in bytes. */
inline constexpr unsigned kEntryLengthOffset = 4;
inline constexpr unsigned kEntryCreatedOffset = 8;
inline constexpr unsigned kEntryClusterOffset = 16;
inline constexpr unsigned kEntryIndexOffset = 20;
inline constexpr unsigned kEntryModifiedOffset = 24;
inline constexpr unsigned kEntryNameOffset = 64;
/** Bytes of a time stamp and of a name. */
inline constexpr unsigned kStampBytes = 8;
inline constexpr unsigned kNameBytes = 32;
/** Mode bits of a directory entry. */
inline constexpr unsigned kModeReadable = 1;
inline constexpr unsigned kModeWritable = 2;
inline constexpr unsigned kModeFile = 0x10;
inline constexpr unsigned kModeDirectory = 0x20;
inline constexpr unsigned kModeExists = 0x8000;
inline constexpr unsigned kModeDirEntry = 0x8427;
inline constexpr unsigned kModeRootParentEntry = 0xa426;
inline constexpr unsigned kModeFileEntry = 0x8497;
/** The characters of a pattern, which no name may hold. */
inline constexpr const char *kWildcards = "*?";

/** Tells whether the entry at a page is a directory. */
inline bool is_directory(const uint8_t *p) {
    return half(p) & kModeDirectory;
}
/** Tells whether the entry at a page is in use. */
inline bool is_used(const uint8_t *p) {
    return half(p) & kModeExists;
}
/** Returns the stored length of an entry. */
inline unsigned length_of(const uint8_t *p) {
    return word(p + kEntryLengthOffset);
}
/** Reads the name of an entry. */
std::string name_of(const uint8_t *p);
/** Writes the current console time as a card time stamp. */
void stamp(uint8_t *p);
/** Fills a directory entry page with a mode, name, first cluster and length. */
void init_entry(uint8_t *p, unsigned mode, const std::string &leaf, unsigned cluster,
                unsigned length);
/** Matches a name against a pattern with star and question mark wildcards. */
bool matches(std::string_view pattern, std::string_view value);
/** Returns the directory part of an absolute path. */
std::string parent_path(const std::string &path);
/** Returns the last part of an absolute path. */
std::string leaf_name(const std::string &path);
/** Turns a path, relative to a working directory, into a clean absolute path, or an empty string
 *  when it is invalid. */
std::string resolve_path(const std::string &cwd, const std::string &path);
/** Bytes that an absolute path stays below. */
inline constexpr size_t kPathLimitBytes = 1024;
} // namespace dfs::sys::mc
