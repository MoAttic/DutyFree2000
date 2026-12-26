// SPDX-License-Identifier: GPL-3.0-or-later
// The whole guest as one block of bytes: save it, go back to it, and digest it. Call these from the
// host side between two fields, never from guest code.
#pragma once
#include "sys/sys_state.h"
#include <cstddef>
#include <cstdint>
#include <span>

/** The sizes of the two parts below, in units of 1048576 bytes. */
inline constexpr size_t kGuestTableMebibytes = 4, kGuestMemoryMebibytes = 38;
/** The bytes in front of the memories, for the registers, the kernel tables, the sound voices and
 *  the blocks the sound library keeps. What they do not use is zero. */
inline constexpr size_t kGuestTableBytes = kGuestTableMebibytes << dfs::guest::kMebibyteShift;
/** The bytes of main memory, GS memory and sound memory, which stand behind the tables in this
 *  order. */
inline constexpr size_t kGuestMemoryBytes = kGuestMemoryMebibytes << dfs::guest::kMebibyteShift;
/** The bytes a saved state takes. */
inline constexpr size_t kGuestStateBytes = kGuestTableBytes + kGuestMemoryBytes;

/** Saves the guest. Equal guests give equal bytes. NotFlat when a thread stands above a host frame,
 *  since no save can name one. */
[[nodiscard]] dfs::guest::StateResult guest_save(std::span<uint8_t> bytes);
/** Puts a saved guest back. A header of another version or size changes nothing. */
[[nodiscard]] dfs::guest::StateResult guest_load(std::span<uint8_t> bytes);

/** Starts or ends the watch over the three memories, which the two calls below need. The memories
 *  have to be watched ones, or the first save stops the run. */
void guest_watch(bool on);
/** Says whether the watch runs. */
[[nodiscard]] bool guest_watching();
/**
 * Saves the guest into a buffer that may hold an older save. The result has the same bytes as
 * guest_save, but only the memory that changed since that older save is copied. A buffer this call
 * did not fill, or whose tables changed since, is filled whole. Between two calls nobody else
 * writes the buffer.
 */
[[nodiscard]] dfs::guest::StateResult guest_save_changed(std::span<uint8_t> bytes);
/** Puts back a state that guest_save_changed wrote and copies only the memory that differs. */
[[nodiscard]] dfs::guest::StateResult guest_load_changed(std::span<uint8_t> bytes);

/** Digests what must match between machines: the memories of the program, the registers and the
 *  kernel. The picture and the sound samples follow from those and stay out. While the watch runs
 *  only the changed memory is read, and the digest is the same. */
[[nodiscard]] uint64_t guest_hash();
