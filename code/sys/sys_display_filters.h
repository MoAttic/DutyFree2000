// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The display filters of MoTech around the show of a device: the lines of an old television and the
// care of an OLED panel.
#include "sys_gpu.h"

namespace dfs::sys {
/** Shows through the filters that the placement turns on, or straight when both are off, and
 *  returns the status of the show. Only the thread of the device may call it. */
int show_filtered(const MoTechGpuApi &device, const MoTechGpuShow &show,
                  const Presentation &placement);
} // namespace dfs::sys
