// SPDX-License-Identifier: GPL-3.0-or-later
// The whole guest as one block of bytes: save it, go back to it, and digest it. Call these from the
// host side between two fields, never from guest code.
#pragma once
#include "sys/sys_state.h"
#include <cstddef>
#include <cstdint>
#include <span>

/** The bytes a saved state takes. The memories of the console are 38 MiB of it. The rest holds the
 *  registers, the kernel tables and the blocks the sound library keeps. */
inline constexpr size_t kGuestStateBytes = size_t{42} << dfs::guest::kMebibyteShift;

/** Saves the guest. Equal guests give equal bytes. NotFlat when a thread stands above a host frame,
 *  since no save can name one. */
[[nodiscard]] dfs::guest::StateResult guest_save(std::span<uint8_t> bytes);
/** Puts a saved guest back. A header of another version or size changes nothing. */
[[nodiscard]] dfs::guest::StateResult guest_load(std::span<uint8_t> bytes);
/** Digests what must match between machines: the memories of the program, the registers and the
 *  kernel. The picture and the sound samples follow from those and stay out. */
[[nodiscard]] uint64_t guest_hash();
