// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ps2_runtime.h"

// Cover guest text including the library calls used by native adapters.
const uint32_t g_ps2RecompiledFunctionTableBase = 0x200000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x300000;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[(g_ps2RecompiledFunctionTableEnd -
                                                             g_ps2RecompiledFunctionTableBase) /
                                                            4]{};
