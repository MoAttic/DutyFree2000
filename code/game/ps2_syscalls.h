/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Group two: the SIF calls the host overrides by symbol name. Group one is not here: it is the trap
 * table of the shim. */
#ifndef PS2_SYSCALLS_H
#define PS2_SYSCALLS_H
#include "ps2_runtime.h"
namespace ps2_syscalls {
#define PS2_SIF(name) void name(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
PS2_SIF(sceSifSendCmd)
PS2_SIF(sceSifLoadModule)
PS2_SIF(sceSifCallRpc)
#undef PS2_SIF
} // namespace ps2_syscalls
#endif
