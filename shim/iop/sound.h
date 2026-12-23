// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "client/snd_public.h"
#include "iop/iop_call.h"

/** Serves a call of the sound or STREAM server and tells whether the id belongs to them. */
bool sound_serve(const IopCall &call);
/** Records bytes the guest wrote to IOP memory so later sound calls can read them back. */
void sound_iop_write(uint32_t iop_addr, const void *src, uint32_t size);
/** Forgets every recorded IOP block and resets the sound state. */
void sound_reset_state();
