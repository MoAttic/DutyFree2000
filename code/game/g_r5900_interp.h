// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ps2_runtime.h"
/** Runs the guest code at the context program counter until it returns to its caller or the runtime
 * stops. */
void r5900_interpret(uint8_t *, R5900Context *, PS2Runtime *);
/** Goes on with a guest thread at the context program counter until the thread ends. */
void r5900_resume(uint8_t *, R5900Context *, PS2Runtime *);
