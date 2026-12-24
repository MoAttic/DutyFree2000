// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_motech.h"

/** The game as MoTech sees it. The engine calls its reseed hook at boot and on every change of the
 *  cvar g_rngSeed. */
const MoTechGameModApi &game_mod();
