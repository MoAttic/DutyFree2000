// SPDX-License-Identifier: GPL-3.0-or-later
// Moves the bones of the game as a clip of a pack character moves its joints. The limbs of the game
// keep their lengths and take the directions of the clip.
#pragma once
#include "body_fit.h"
#include <array>

namespace df::level {

/** A bone as a pose of MoTech. */
MoTechPose pose_of(const BonePose &bone);
/** A pose of MoTech as a bone. */
BonePose bone_of(const MoTechPose &pose);

/** Poses a body of the game after the clips of one character. */
class BodyPoser {
  public:
    /** Pairs the joints of a character with the bones of a resting body. Throws as fit_body does.
     *  The rig belongs to the caller and has to stay. */
    BodyPoser(const MoTechRig &rig, const MoTechDoll &doll, const BodyPose &rest);

    /** The bones at a time of a clip, in seconds. A clip that loops starts again after its last
     *  frame, which is the pose of its first one. Any other holds its last frame. */
    BodyPose at(const MoTechClip &clip, float seconds) const;

    /** How much larger the body of the game is than the character. */
    float size() const {
        return match_.size;
    }

  private:
    const MoTechRig &rig_;
    BodyMatch match_;
    BodyPose rest_;
};

} // namespace df::level
