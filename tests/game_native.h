// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

struct R5900Context;
struct PS2Runtime;

#ifdef __cplusplus
extern "C" {
#endif
/** Counts one call in the first byte of guest memory. */
void native_entry(uint8_t *ram, struct R5900Context *ctx, struct PS2Runtime *rt);
#ifdef __cplusplus
}
#endif
