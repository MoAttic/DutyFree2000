// SPDX-License-Identifier: GPL-3.0-or-later
// The CD, file I/O and STREAM servers of the shim (cd.cpp) and the test hooks of them.
#pragma once
#include "sys/sys_asset.h"
#include <cstdint>
#include <functional>
#include <string_view>
/** Opens a loose file of the mounted mod pack by disc path. Null means the pack lacks the file. */
using CdModLookup = std::function<dfs::sys::Asset(std::string_view)>;
bool cd_open(const char *path, CdModLookup mod = {});
// True when the id is a CD, file I/O or STREAM server and the call was served. False for any other
// server. A call of those servers that is not listed stops the run through shim_missing.
bool cd_serve(uint32_t server_id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
              uint32_t rsize, uint32_t endfn, uint32_t endarg);
uint32_t cd_read_sectors(uint32_t lsn, uint32_t n, uint8_t *dst);
// Reads issued to the disc image file since it was opened.
uint64_t cd_file_reads();
bool cd_find_file(const char *path, uint32_t *size, uint32_t *lsn, uint8_t *date8);
void cd_reset_state();
void cd_set_region(const char *region);
const char *cd_romver();
uint32_t cd_callback_fn();
