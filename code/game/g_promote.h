// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct R5900Context;
typedef struct PS2Runtime PS2Runtime;

typedef void (*game_native_fn)(uint8_t *, struct R5900Context *, PS2Runtime *);

// Select before boot. Each version retains its own registrations until clear.
bool game_promote_select(const char *version);
const char *game_version(void);
bool game_promote_address(uint32_t address, game_native_fn handler);
bool game_promote_symbol(const char *symbol, game_native_fn handler);
game_native_fn game_promote_lookup(uint32_t address);
/** Puts a wrapper on a function slot of the selected version, over a handler that stands there or
 *  over the guest code, and gives what stood there. False when the address is no slot. */
bool game_promote_wrap(uint32_t address, game_native_fn wrapper, game_native_fn *previous);
const game_native_fn *game_promote_table(uint32_t *slot_count);
void game_promote_clear(void);
