// SPDX-License-Identifier: GPL-3.0-or-later
// Puts the mesh of a pack character on the bones of the game. The two skeletons share no names and
// no lengths. The doll of the character says which of its joints is a knee or an elbow, and each
// limb is turned, stretched and moved to lie along the limb of the game.
#pragma once
#include "body_mesh.h"
#include <array>

extern "C" {
#include <motech/character_doll.h>
#include <motech/character_model.h>
#include <motech/character_rig.h>
}

namespace df::level {

/** Where the bones of a body rest. */
using BodyRest = std::array<Triple, kBodyBones>;

/**
 * Fits a character to a resting body. The slot of a triangle is the material of its part. Throws
 * std::runtime_error, with the joint in words, when the doll lacks a joint that every body of the
 * game has, and when a part has no skin.
 */
BodyMesh fit_body(const MoTechRig &rig, const MoTechDoll &doll, const MoTechModel &model,
                  const BodyRest &rest);

} // namespace df::level
