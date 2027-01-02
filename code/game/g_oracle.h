// SPDX-License-Identifier: GPL-3.0-or-later
// The oracle of the guest functions: a record of what each call of a chosen function takes and
// leaves. One run with Native promotion off records the guest and one with it on records the native
// functions, and the first line that differs names the function and the call. Both runs need the
// same g_rngSeed, the work clock (diag_realtime 0) and the same input, such as one demo.
#pragma once
#include "g_public.h"
#include <cstdint>
#include <cstdio>
#include <string_view>

/** The most calls of one function that are recorded. Every record compares all of memory. */
inline constexpr uint32_t kOracleCallsPerFunction = 64;
/** The bytes under the stack pointer of a call that its record leaves out. They are the dead
 *  frames of the functions it called, which native code does not write. */
inline constexpr uint32_t kOracleDeadStackBytes = 0x4000;

/**
 * Records every call of the listed functions of the selected version into a file, which it owns
 * and closes. A line of the list is an address as 0x and eight hex digits, a tab and a name, as
 * df_tool count-functions writes it. Call it after game_register_native_promotions. Throws on an
 * empty or bad list and on an address that is no function slot.
 *
 * A record is one line of tabs: the number of the call, the name, the address, a0 to a3 and t0 to
 * t3, f12 to f19, then v0, v1, f0, how many bytes of memory and scratchpad the call changed and a
 * hash of them with their addresses. A function that returns nothing leaves v0, v1 and f0 to
 * chance, so compare the other columns for it.
 */
void game_oracle_start(std::string_view functions, std::FILE *record,
                       uint32_t calls_per_function = kOracleCallsPerFunction);

/** Ends the record and closes its file. The wrappers stay until game_promote_clear. */
void game_oracle_stop();
