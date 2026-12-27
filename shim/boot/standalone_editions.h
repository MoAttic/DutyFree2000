// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace dfs::boot {
/** One edition of the game, with the digest of its program and the boot file it names. */
struct Edition {
    const char *id, *digest, *boot;
};
inline constexpr Edition editions[] = {
#include "editions.inc"
};
} // namespace dfs::boot
