// SPDX-License-Identifier: GPL-3.0-or-later
// The anatomy of a character from what the guest keeps of it. Bones are numbered in the order the
// guest walks them, which is the order of the tracks of an animation and of the rest pose.
#include "boot/game_anatomy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace dfs::anatomy {
using figure::peek;
using figure::Skeleton;
namespace {
/** From an object: its skeleton and its bone table. */
constexpr uint32_t kObjectSkeleton = 88, kObjectBones = 92;
/** From a skeleton: its rest pose. From a bone table: the matrix of each bone, of the head and of
 *  both hands. */
constexpr uint32_t kSkeletonPose = 4, kBoneMatrices = 0, kHeadMatrix = 20, kLeftHandMatrix = 24,
                   kRightHandMatrix = 28;
/** A bone of the rest pose: its place and its turn against its parent, x, y, z and w. */
struct Rest {
    MoTechVec3 place;
    MoTechQuat turn;
};
static_assert(sizeof(Rest) == sizeof(MoTechVec3) + sizeof(MoTechQuat));
/** The bones of an arm from the trunk to the hand. A shorter one lacks the first or the last. */
constexpr std::array<uint32_t, 4> kArm = {MOTECH_ANATOMY_CLAVICLE, MOTECH_ANATOMY_SHOULDER,
                                          MOTECH_ANATOMY_ELBOW, MOTECH_ANATOMY_WRIST};
constexpr size_t kLeastLimb = 2;
constexpr float kNoTurn = 1e-6f;
/** The farthest an elbow or a knee may rest past straight, as a sine. The guest rests them bent, so
 *  one that rests bent the other way is read wrong. */
constexpr float kRestBack = 0.1f;

/** The bone that owns the matrix which the bone table names at a place. */
std::optional<size_t> named(uint32_t table, uint32_t place, const Skeleton &skeleton) {
    const auto matrix = peek<int32_t>(table + place);
    for (size_t i = 1; matrix && i < skeleton.bones.size(); ++i) {
        if (skeleton.bones[i].matrix == *matrix) {
            return i;
        }
    }
    return {};
}

/** The parent of a bone that is not the first one. */
size_t above(const Skeleton &skeleton, size_t bone) {
    return static_cast<size_t>(skeleton.bones[bone].parent);
}

/** Names the bones from the head down to the first one, which has no joint. */
void name_trunk(const Skeleton &skeleton, size_t head, std::vector<Bone> &body) {
    for (size_t i = above(skeleton, head); i != 0; i = above(skeleton, i)) {
        body[i].anatomy = MOTECH_ANATOMY_SPINE;
    }
    body[head].anatomy = MOTECH_ANATOMY_NECK;
}

/** Names the bones from a hand up to the trunk. False when they are no arm. */
bool name_arm(const Skeleton &skeleton, size_t hand, std::vector<Bone> &body) {
    std::vector<size_t> arm;
    for (size_t i = hand; i != 0 && body[i].anatomy == 0; i = above(skeleton, i)) {
        arm.push_back(i);
    }
    if (arm.size() < kLeastLimb || arm.size() > kArm.size()) {
        return false;
    }
    std::reverse(arm.begin(), arm.end());
    const size_t first = arm.size() == kArm.size() ? 0 : 1;
    for (size_t i = 0; i < arm.size(); ++i) {
        body[arm[i]].anatomy = kArm[first + i];
    }
    return true;
}

/** Names what is left, which is the legs, each from the trunk down. False for a bone that hangs
 *  anywhere else. */
bool name_legs(const Skeleton &skeleton, std::vector<Bone> &body) {
    for (size_t i = 1; i < body.size(); ++i) {
        if (body[i].anatomy != 0) {
            continue;
        }
        const size_t parent = above(skeleton, i);
        switch (parent == 0 ? uint32_t{MOTECH_ANATOMY_SPINE} : body[parent].anatomy) {
        case MOTECH_ANATOMY_SPINE:
            body[i].anatomy = MOTECH_ANATOMY_HIP;
            break;
        case MOTECH_ANATOMY_HIP:
            body[i].anatomy = MOTECH_ANATOMY_KNEE;
            break;
        case MOTECH_ANATOMY_KNEE:
        case MOTECH_ANATOMY_ANKLE:
            body[i].anatomy = MOTECH_ANATOMY_ANKLE;
            break;
        default:
            return false;
        }
    }
    return true;
}

/** Reads the turn of every bone at rest and the side of the body it hangs on. False when the guest
 *  has no such pose. */
bool read_rest(uint32_t object, uint32_t table, const Skeleton &skeleton, std::vector<Bone> &body) {
    const auto slot = peek<uint32_t>(object + kObjectSkeleton);
    const auto pose = slot ? peek<uint32_t>(*slot + kSkeletonPose) : std::nullopt;
    const auto matrices = peek<uint32_t>(table + kBoneMatrices);
    if (pose.value_or(0) == 0 || matrices.value_or(0) == 0) {
        return false;
    }
    std::vector<MoTechPose> placed;
    for (uint32_t i = 0; i < body.size(); ++i) {
        const auto matrix = peek<int32_t>(*matrices + i * static_cast<uint32_t>(sizeof(int32_t)));
        const auto rest = peek<Rest>(*pose + i * static_cast<uint32_t>(sizeof(Rest)));
        if (matrix != skeleton.bones[i].matrix || !rest) {
            return false;
        }
        const float length = motech_quat_dot(rest->turn, rest->turn);
        const bool finite = std::isfinite(length) && std::isfinite(motech_vec3_length(rest->place));
        if (!finite || length < kNoTurn) {
            return false;
        }
        const MoTechPose local{rest->place, motech_quat_normalize(rest->turn)};
        placed.push_back(i == 0 ? local : figure::within(placed[above(skeleton, i)], local));
        body[i].rest = placed[i].rotation;
        body[i].side = placed[i].position.x < placed[0].position.x ? -1.0f : 1.0f;
    }
    return true;
}

/** Counts a bone of the back or a collar bone from its rest. Those bones are short and lean while
 *  the body stands straight. */
void lean(MoTechJointPlace &place, MoTechVec3 rest) {
    if (place.anatomy == MOTECH_ANATOMY_SPINE || place.anatomy == MOTECH_ANATOMY_CLAVICLE) {
        const float along = motech_vec3_dot(place.bend, rest);
        place.along = rest;
        place.bend =
            motech_vec3_normalize(motech_vec3_sub(place.bend, motech_vec3_scale(rest, along)));
    }
}

/** Tells whether an elbow or a knee rests bent the way it was bound. */
bool rests_right(const MoTechJointPlace &place, MoTechVec3 rest) {
    const bool hinge =
        place.anatomy == MOTECH_ANATOMY_ELBOW || place.anatomy == MOTECH_ANATOMY_KNEE;
    return !hinge || motech_vec3_dot(rest, place.bend) >= -kRestBack;
}
} // namespace

std::optional<std::vector<Bone>> read(uint32_t object, const Skeleton &skeleton, std::string &why) {
    const auto table = peek<uint32_t>(object + kObjectBones);
    const auto head = table ? named(*table, kHeadMatrix, skeleton) : std::nullopt;
    const auto left = table ? named(*table, kLeftHandMatrix, skeleton) : std::nullopt;
    const auto right = table ? named(*table, kRightHandMatrix, skeleton) : std::nullopt;
    if (!head || !left || !right) {
        why = "the bone table names no head or no hands";
        return {};
    }
    std::vector<Bone> body(skeleton.bones.size());
    name_trunk(skeleton, *head, body);
    if (!name_arm(skeleton, *left, body) || !name_arm(skeleton, *right, body)) {
        why = "a hand hangs on no arm";
        return {};
    }
    if (!name_legs(skeleton, body)) {
        why = "a bone belongs to no limb";
        return {};
    }
    if (!read_rest(object, *table, skeleton, body)) {
        why = "the skeleton has no rest pose";
        return {};
    }
    return body;
}

bool bind(const Tie &tie, MoTechRagdollJoint &joint) {
    const MoTechPose &upper = tie.bones[tie.parent], &lower = tie.bones[tie.bone];
    const Bone &bone = tie.body[tie.bone];
    // Both bones at rest, as far apart as they are now.
    const MoTechPose upper_rest{{0, 0, 0}, tie.body[tie.parent].rest};
    const MoTechVec3 pivot =
        motech_quat_rotate(upper_rest.rotation, figure::seen_from(upper, lower).position);
    MoTechJointPlace place{};
    place.anatomy = bone.anatomy;
    place.parent = figure::within(upper_rest, figure::seen_from(upper, tie.limbs[tie.parent]));
    place.child = figure::within({pivot, bone.rest}, figure::seen_from(lower, tie.limbs[tie.bone]));
    place.pivot = pivot;
    const MoTechTrunk trunk{{bone.side, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    const MoTechVec3 y = {0, 1, 0}; // the way a body lies
    const MoTechVec3 above = motech_quat_rotate(place.parent.rotation, y);
    const MoTechVec3 rest = motech_quat_rotate(place.child.rotation, y);
    place.bone = rest;
    if (motech_joint_stance(&trunk, above, &place) != MOTECH_OK) {
        return false;
    }
    lean(place, rest);
    return rests_right(place, rest) && motech_joint_bind(&place, &joint) == MOTECH_OK &&
           motech_joint_settle(&tie.limbs[tie.parent], &tie.limbs[tie.bone], &joint) == MOTECH_OK;
}
} // namespace dfs::anatomy
