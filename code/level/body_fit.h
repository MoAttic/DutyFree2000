// SPDX-License-Identifier: GPL-3.0-or-later
// Puts the mesh of a pack character on the bones of the game. The two skeletons share no names and
// no lengths. The doll of the character says which of its joints is a knee or an elbow, and each
// limb is turned, stretched and moved to lie along the limb of the game.
#pragma once
#include "body_mesh.h"
#include <array>
#include <vector>

extern "C" {
#include <motech/character_doll.h>
#include <motech/character_model.h>
#include <motech/character_rig.h>
}

namespace df::level {

/** Where a joint stands in the space of the character. */
struct Stand {
    MoTechVec3 place{};
    MoTechQuat turn{0, 0, 0, 1};
};

/** How a character lies on a body of the game. */
struct BodyMatch {
    std::vector<Stand> stands; /**< Its joints as it stands straight. */
    /** The joint that each bone follows, or kNoBone. */
    std::array<int, kBodyBones> joint{};
    /** The turn that takes a limb of the character to the limb of the resting body. */
    std::array<MoTechQuat, kBodyBones> turn{};
    float size = 1; /**< How much larger the body is. */
};

/** Matches a character with a resting body. Throws as fit_body does for its joints. */
BodyMatch match_body(const MoTechRig &rig, const MoTechDoll &doll, const BodyRest &rest);

/**
 * Fits a character to a resting body. The slot of a triangle is the material of its part. Throws
 * std::runtime_error, with the joint in words, when the doll lacks a joint that every body of the
 * game has, and when a part has no skin.
 */
BodyMesh fit_body(const MoTechRig &rig, const MoTechDoll &doll, const MoTechModel &model,
                  const BodyRest &rest);

} // namespace df::level
