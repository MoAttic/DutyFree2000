// SPDX-License-Identifier: GPL-3.0-or-later
// Weapon, look and aim inverse kinematics of a living character. A held gun prop says which hand
// matrix it follows, and its type says how it lies in that hand, so the barrel is known. The arm of
// each gun turns until the barrel lies along the aim the guest keeps for the character, the head
// turns as far, and a free left hand stays where the animation holds it on the gun of the right
// hand. A gun far from the aim, as one that is lowered or reloaded, stays as it is animated. Only
// guest memory is read, so a replay gets equal bits.
#pragma once
#include "boot/game_figure.h"
#include <cstdint>
#include <vector>

namespace dfs::hands {
/** A living character whose matrices the guest just rebuilt. */
struct Posed {
    uint32_t object, prop;
    const figure::Skeleton &skeleton;
    const figure::Affine &place;
};
/** Turns the arms and the head of a character to its aim. The bones are in the space of the
 *  character. Every bone that moved is marked. */
void aim(const Posed &posed, std::vector<MoTechPose> &bones, std::vector<bool> &moved);
} // namespace dfs::hands
