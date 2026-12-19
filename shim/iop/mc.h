// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
// Resolve the memory card directory. Explicit overrides win, then portable.txt beside the binary,
// then LOCALAPPDATA/DutyFree2000/memcards on Windows, then XDG_DATA_HOME/dutyfree2000/memcards on
// Linux.
std::filesystem::path mc_resolve_dir(const char *explicit_dir, const char *local_app_data,
                                     bool is_windows,
                                     const std::filesystem::path &portable_dir = {},
                                     const char *xdg_data_home = nullptr,
                                     const char *home = nullptr);
// Mount the first image and leave the second slot empty.
bool mc_set_dir(const char *dir);
bool mc_set_slots(bool first, bool second);
void mc_reset_state();
// True when the id is the memory card server. A function not listed stops the run through
// shim_missing.
bool mc_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
              uint32_t rsize, uint32_t endfn, uint32_t endarg);
