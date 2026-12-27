// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ps2_runtime.h"
/** Runs the guest code at the context program counter until it returns to its caller or the runtime
 * stops. */
void r5900_interpret(uint8_t *, R5900Context *, PS2Runtime *);
/** The same for a hook that stands on the function at the program counter: it runs the guest code
 * of that function and does not look for a native routine there. */
void r5900_interpret_body(uint8_t *, R5900Context *, PS2Runtime *);
/** Goes on with a guest thread at the context program counter until the thread ends. */
void r5900_resume(uint8_t *, R5900Context *, PS2Runtime *);
