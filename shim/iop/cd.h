// SPDX-License-Identifier: GPL-3.0-or-later
// The CD, file I/O and STREAM servers of the shim (cd.cpp) and the test hooks of them.
#pragma once
#include "iop/iop_call.h"
#include "sys/sys_asset.h"
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
/** Opens the file of the host that stands for one of the disc, by its disc path: one of a mod, or a
 *  music track of the pack. Null leaves the path to the disc. A std::system_error says that there
 * is no such file, and the one of the disc is not taken either. */
using CdLookup = std::function<dfs::sys::Asset(std::string_view)>;
/** Builds a file of the disc by its path from the open files of the pack. Nothing for a path that
 * is none of them. */
using CdBuild = std::function<std::optional<std::vector<uint8_t>>(std::string_view)>;
/** The sectors of a file on the disc. */
struct CdPlace {
    uint32_t start = 0, sectors = 0;
};
/** What the disc of an installed edition looked like. The edition keeps no image of it. */
struct CdVolume {
    uint32_t sectors = 0; /**< Of the whole disc. */
    std::map<std::string, CdPlace, std::less<>> places;
};
/** Opens the disc image or folder at a path. A file of the host wins over the one of the disc. */
bool cd_open(const char *path, CdLookup files = {});
/** Opens an edition that has no disc. A file of the host wins over a built one. A built file has
 * the sectors of its place, and one that is too large for it lies behind the disc. */
void cd_mount(CdVolume volume, CdLookup files, CdBuild build);
/**
 * Serves a call of a CD, file I/O or STREAM server and returns true. Any other server gives false.
 * A call of those servers that is not listed stops the run through shim_missing.
 */
bool cd_serve(const IopCall &call);
/** Reads n sectors from lsn into dst, with zeros past the end, and returns the file count. */
uint32_t cd_read_sectors(uint32_t lsn, uint32_t n, uint8_t *dst);
/** Counts the reads issued to the disc image file since it was opened. */
uint64_t cd_file_reads();
/** Searches a path on the disc and fills size, start sector and date, or returns false. */
bool cd_find_file(const char *path, uint32_t *size, uint32_t *lsn, uint8_t *date8);
/** Resets the state of the servers and forgets the region. */
void cd_reset_state();
/** Sets the console region from a word such as eu, pal, us or an empty word to clear it. */
void cd_set_region(const char *region);
/** Returns the ROMVER string of the console for the current region. */
const char *cd_romver();
/** Returns the end function of the open call that the callback server holds. */
uint32_t cd_callback_fn();
