// SPDX-License-Identifier: GPL-3.0-or-later
// Which joint of a body each bone of a character is, and how the bones turn while it stands at
// rest. The guest tells both itself: its bone table names the head and the two hands, and its
// skeleton holds the rest pose that the model was bound in. An object that does not tell them all
// has no anatomy, and its character gets no ragdoll.
#pragma once
#include "boot/game_figure.h"
#include <optional>
#include <string>
#include <vector>

extern "C" {
#include <motech/ragdoll_anatomy.h>
}

namespace dfs::anatomy {
/** One bone at rest. */
struct Bone {
    uint32_t anatomy = 0; // MoTechAnatomy, zero for the first bone
    float side = 1;       // 1 for a limb on the side of the x axis and -1 for one on the other
    MoTechQuat rest{};    // its turn in the space of the character, which looks along z
};
/** A bone and its parent as a ragdoll starts. */
struct Tie {
    size_t bone, parent;
    const std::vector<Bone> &body;
    const std::vector<MoTechPose> &bones; // where the bones are
    const std::vector<MoTechPose> &limbs; // where the body of each bone is
};

/** Reads the anatomy of an object. Empty when the guest does not tell all of it, and then the text
 *  says what is missing. */
std::optional<std::vector<Bone>> read(uint32_t object, const figure::Skeleton &skeleton,
                                      std::string &why);
/** Binds a bone to its parent by its anatomy, in the rest pose, and fits the joint to the pose the
 *  ragdoll starts from. False when the bone has no shape, which leaves the joint without anatomy. */
bool bind(const Tie &tie, MoTechRagdollJoint &joint);
} // namespace dfs::anatomy
