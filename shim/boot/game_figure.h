// SPDX-License-Identifier: GPL-3.0-or-later
// A character of the guest as bones: the tree of parts in front of its model, and one 4 by 4 matrix
// per part, for row vectors, in the space of the character. The ragdolls and the foot and arm
// solvers read and write the bones here. Only plain arithmetic and square roots are used, so every
// machine gets the same bits.
#pragma once
#include "ee/guest.h"
#include "ps2_runtime.h"
#include "sys/sys_motech.h"
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

extern "C" {
#include <motech/animation.h>
#include <motech/physics.h>
}

namespace dfs::figure {
/** The model of an object. */
inline constexpr uint32_t kObjectModel = 0;
/** Bones a skeleton holds at most, as a ragdoll has no more joints. */
inline constexpr size_t kMaxBones = MOTECH_RAGDOLL_MAX_JOINTS;

/** An affine matrix for row vectors: where the three axes and the origin go. */
struct Affine {
    MoTechVec3 x, y, z, origin;
};

/** Gives the matrix that applies the first one and then the second. */
Affine then(const Affine &a, const Affine &b);
/** Inverts a matrix. Empty when it is flat. */
std::optional<Affine> inverse(const Affine &m);
/** Gives the rotation of three axes that stand at right angles and have length one. */
MoTechQuat rotation_of(MoTechVec3 x, MoTechVec3 y, MoTechVec3 z);
/** Gives the matrix of a pose. */
Affine matrix_of(const MoTechPose &pose);
/** Places a pose that is given inside another one. */
MoTechPose within(const MoTechPose &outer, const MoTechPose &inner);
/** Gives a pose as another one sees it. */
MoTechPose seen_from(const MoTechPose &outer, const MoTechPose &pose);
/** Gives the pose of a matrix, without its scale. */
MoTechPose pose_of(const Affine &m);

/** Copies a plain value out of guest memory. Empty for an address outside it. */
template <class T> std::optional<T> peek(uint32_t address) {
    const uint32_t offset = address & kGuestPhysMask;
    if (address == 0 || offset > PS2_RAM_SIZE - sizeof(T)) {
        return {};
    }
    T value;
    std::memcpy(&value, g_ram + offset, sizeof value);
    return value;
}

/** A bone of a skeleton: its matrix and its parent bone, -1 for the first one. */
struct Bone {
    int matrix = 0, parent = -1;
};
/** A matrix and the bone it moves with. A skin join is the guest's copy of the matrix of the bone
 *  below it, so it stands where that bone stands. */
struct Follower {
    int matrix = 0, bone = 0;
    bool join = false;
};
/** The skeleton of a model: its bones, parents first, and the bone each matrix follows. */
struct Skeleton {
    std::vector<Bone> bones;
    std::vector<Follower> matrices;
};

/** Reads the skeleton of a model in the order the guest walks its parts. Empty when the tree is not
 *  one, or has no bone. */
std::optional<Skeleton> read_skeleton(uint32_t model);
/** Reads one matrix of an object. Empty when it lies outside memory or holds no numbers. */
std::optional<Affine> read_matrix(uint32_t object, int index);
/** Gives the sine and the cosine of an angle in degrees, equal on every processor. */
std::pair<float, float> sine_cosine(float degrees);
/** Reads the bones of an object in the space of the character. Empty when one cannot be read. */
std::vector<MoTechPose> read_bones(uint32_t object, const Skeleton &skeleton);
/** The parent of each bone. */
std::vector<int32_t> parents_of(const Skeleton &skeleton);
/** Gives every bone in the space of its parent. */
std::vector<MoTechTransform> local_pose(const Skeleton &skeleton,
                                        const std::vector<MoTechPose> &bones);
/** Gives every bone of a pose in the space of the character. */
std::vector<MoTechPose> place_pose(const Skeleton &skeleton,
                                   const std::vector<MoTechTransform> &pose);
/** Marks a bone and all that hang on it. */
void mark_below(const Skeleton &skeleton, size_t start, std::vector<bool> &moved);
/** Where a prop stands in the level, turned as it was spawned or last aimed. */
std::optional<Affine> placement(uint32_t prop);
/** Where a prop stands as the guest draws it. Character Select spawns a character with its back to
 *  the player and turns it only for the draw. */
std::optional<Affine> drawn_placement(uint32_t prop);
/** Moves bones of an object to new places in the space of the character. Every matrix moves with
 *  the bone it follows, so the skin between two bones follows. A skin join takes the new origin of
 *  its bone, so it never drifts from it. A bone without a place stays, and nothing is written when
 *  one bone cannot be read. */
void move_bones(uint32_t object, const Skeleton &skeleton,
                std::span<const std::optional<Affine>> places);
} // namespace dfs::figure
