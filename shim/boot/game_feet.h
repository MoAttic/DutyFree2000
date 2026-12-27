// SPDX-License-Identifier: GPL-3.0-or-later
// The Animation plugin of the engine, and the inverse kinematics of the living. After the guest
// poses a living character, its weapons and head turn to its aim as game_hands tells, and each leg
// is bent through the MoTech character blend so that its foot stands as high over the step or the
// slope below as the animation holds it over its own floor. The solvers give equal bits on every
// processor. Off, no guest byte changes.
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
