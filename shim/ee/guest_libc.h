// SPDX-License-Identifier: GPL-3.0-or-later
// The newlib memory and string routines of the guest, served on the host. Only integer routines
// are served: every routine that computes floats runs as the guest code, on the PS2 float unit.
#pragma once
#include "ps2_runtime.h"

namespace guest_libc {
void copy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void fill(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void compare(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void compare_bounded(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void copy_text(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void copy_text_bounded(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void text_length(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void find_byte(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
} // namespace guest_libc
