// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "client/snd_public.h"

bool sound_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
                 uint32_t rsize, uint32_t endfn, uint32_t endarg);
void sound_iop_write(uint32_t iop_addr, const void *src, uint32_t size);
void sound_reset_state();
