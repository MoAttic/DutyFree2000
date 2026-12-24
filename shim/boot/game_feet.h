// SPDX-License-Identifier: GPL-3.0-or-later
// The Animation plugin of the engine, and the limbs it keeps above the floor. After the guest poses
// a living character, a limb whose end sank below the floor of that character is bent until the end
// lies on it. The solver gives no equal bits on two processors, so a network match refuses it. Off,
// no guest byte changes.
#pragma once
#include "sys/sys_motech.h"

extern "C" {
#include <motech/animation.h>
}

namespace dfs::feet {
/** The Animation plugin of the engine, which lives as long as the process. Throws when it cannot
 *  start. */
const MoTechAnimationApi &plugin();
/** Listens for poses, behind whoever listens already. */
void start();
/** Stops listening and hands the poses back to the listener before. */
void stop();
} // namespace dfs::feet
