// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The MoTech OLED health filter around the show of a device.
#include "sys_gpu.h"

namespace dfs::sys {
/** Shows through the OLED health filter of a MoTechOledCareMode, or straight when it is off, and
 *  returns the status of the show. Only the thread of the device may call it. */
int show_with_care(const MoTechGpuApi &device, const MoTechGpuShow &show, uint32_t mode);
} // namespace dfs::sys
