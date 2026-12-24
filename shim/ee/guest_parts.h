// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the guest state, each walked by the file that owns its fields. What a part leaves
// out is named at its walk. The two parts of the sound chip are in client/snd_public.h.
#pragma once
#include "sys/sys_state.h"

/** The scratchpad, timers, DMA, the IOP heap and the counters of the work clock. */
void walk_ee(dfs::guest::StateIo &io);
/** Threads with their registers, semaphores, alarms, handlers and the clock. */
void walk_kernel(dfs::guest::StateIo &io);
/** The VIF1 registers and the bytes it has not used yet. */
void walk_vif(dfs::guest::StateIo &io);
/** The VU1 registers and both its memories. */
void walk_vu1(dfs::guest::StateIo &io);
/** GS registers and the GIF tag and image move in progress. The GPU targets stay out. */
void walk_gs(dfs::guest::StateIo &io);
/** The vertices of the primitive being built and the field parity of each buffer. */
void walk_gs_draw(dfs::guest::StateIo &io);
/** The memory the sound library wrote on the IOP. */
void walk_iop_sound(dfs::guest::StateIo &io);
/** The ragdolls and the poses they start from. */
void walk_bodies(dfs::guest::StateIo &io);
/** The disc servers. The disc itself never changes. */
void walk_cd(dfs::guest::StateIo &io);
/** The open pad ports and the pads of the last step. */
void walk_pad(dfs::guest::StateIo &io);
