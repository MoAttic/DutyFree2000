// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "client/in_public.h"

// Script entries are frame based: `from:hold:input`, with `+` for buttons.
// Axes are `lx=0..255`, `ly=0..255`, `rx=0..255`, `ry=0..255`.
int pad_init(const char *list, const char *window = nullptr);
bool pad_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
               uint32_t rsize);
void pad_tick();
