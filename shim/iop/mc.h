// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "iop/iop_call.h"
#include <cstdint>
#include <filesystem>

/** The facts that decide where the memory card images live. */
struct McDirInputs {
    const char *explicit_dir = nullptr;
    const char *local_app_data = nullptr;
    bool is_windows = false;
    std::filesystem::path portable_dir = {};
    const char *xdg_data_home = nullptr;
    const char *home = nullptr;
};
/**
 * Resolves the memory card directory. Explicit overrides win, then portable.txt beside the binary,
 * then LOCALAPPDATA/DutyFree2000/memcards on Windows, then XDG_DATA_HOME/dutyfree2000/memcards on
 * Linux.
 */
std::filesystem::path mc_resolve_dir(const McDirInputs &inputs);
/** Mounts the first image in a directory and leaves the second slot empty. */
bool mc_set_dir(const char *dir);
/** Inserts or removes each of the two slots and tells whether the change worked. */
bool mc_set_slots(bool first, bool second);
/** Flushes both cards and forgets every open handle. */
void mc_reset_state();
/**
 * Serves a call of the memory card server and returns true, or false for another server.
 * A function not listed stops the run through shim_missing.
 */
bool mc_serve(const IopCall &call);
