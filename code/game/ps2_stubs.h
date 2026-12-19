/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS2_STUBS_H
#define PS2_STUBS_H
#include "ps2_runtime.h"
namespace ps2_stubs {
#define PS2_SIF(name) void name(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
PS2_SIF(sceSifWriteBackDCache)
PS2_SIF(sceSifSyncIop)
PS2_SIF(sceSifSetDma)
PS2_SIF(sceSifRebootIop)
PS2_SIF(sceSifInitRpc)
PS2_SIF(sceSifInitIopHeap)
PS2_SIF(sceSifInitCmd)
PS2_SIF(sceSifCheckStatRpc)
PS2_SIF(sceSifBindRpc)
PS2_SIF(sceSifAllocIopHeap)
PS2_SIF(sceSifAddCmdHandler)
#undef PS2_SIF
} // namespace ps2_stubs
#endif
