// SPDX-License-Identifier: GPL-3.0-or-later
// A body of the game as its files hold it: 18 bones in one tree, the same for every character, and
// a mesh that stands in the resting pose. The game itself moves the corners into the space of
// their bones when it loads the file.
#pragma once
#include "ob_model.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

/** The bones of a body in the order of its animations. */
enum BodyBone : uint8_t {
    kHips,
    kWaist,
    kChest,
    kLeftClavicle,
    kLeftArm,
    kLeftForearm,
    kLeftHand,
    kRightClavicle,
    kRightArm,
    kRightForearm,
    kRightHand,
    kHead,
    kLeftThigh,
    kLeftShin,
    kLeftFoot,
    kRightThigh,
    kRightShin,
    kRightFoot,
    kBodyBones
};
/** What kBodyAbove says of the hips. */
inline constexpr int kNoBone = -1;
/** The bone that each bone hangs on. */
inline constexpr std::array<int, kBodyBones> kBodyAbove = {
    kNoBone,      kHips,      kWaist,         kChest,    kLeftClavicle, kLeftArm,
    kLeftForearm, kChest,     kRightClavicle, kRightArm, kRightForearm, kChest,
    kHips,        kLeftThigh, kLeftShin,      kHips,     kRightThigh,   kRightShin};

/** The bone that a bone hangs on, or kNoBone for the hips. */
inline constexpr int bone_above(int bone) {
    return kBodyAbove.at(static_cast<size_t>(bone));
}

/** The numbers of a place or a direction. */
inline constexpr size_t kAxes = 3;
/** Three numbers of a corner. */
using Triple = std::array<float, kAxes>;

/** The numbers of a turn. */
inline constexpr size_t kQuaternionFloats = 4;
/** Where a bone stands in the space of the character, and its turn as a quaternion x, y, z, w. */
struct BonePose {
    Triple place{};
    std::array<float, kQuaternionFloats> turn{0, 0, 0, 1};
};
/** Every bone of a body. */
using BodyPose = std::array<BonePose, kBodyBones>;
/** Where the bones of a body rest. */
using BodyRest = std::array<Triple, kBodyBones>;

/** One corner of a body. */
struct BodyCorner {
    Triple place{};  /**< In metres in the resting pose, y up, the face to +z. */
    Triple normal{}; /**< Of length 1. */
    float u = 0, v = 0;
    uint8_t bone = kHips;
};

/** One triangle of a body. Its bones are one, or two of which one hangs on the other. */
struct BodyTriangle {
    ObTriangle corners{};
    int32_t slot = 0; /**< The entry of the texture list. */
};

/** The mesh of a body. */
struct BodyMesh {
    std::vector<BodyCorner> corners;
    std::vector<BodyTriangle> triangles;
};

/** A texture of a body: one of the numbered files of the game, or a picture inside the model. */
struct BodyTexture {
    uint32_t number = 0;        /**< Counts when there are no bytes. */
    std::vector<uint8_t> qpm{}; /**< The bytes of a QPM file. */
};

/**
 * The model file of a body. The textures are all numbered or all inside. Throws std::runtime_error
 * for a mesh without triangles, a triangle whose bones do not touch, a corner or a slot that is not
 * there and a mix of textures.
 */
std::vector<uint8_t> write_body(const BodyMesh &mesh, std::span<const BodyTexture> textures);

/**
 * Moves corners to other bones until the bones of every triangle touch. Corners at one place move
 * together, so no gap opens. A corner of the chest at the seam of a sleeve goes to the clavicle.
 * Then the deeper one of two bones that do not touch gives way to the bone above it, so this always
 * ends.
 */
void join_bones(BodyMesh &mesh);

/** The bones in the first pose of an animation of a body, such as the resting pose of a skeleton.
 * The game multiplies each step from bone to bone by the scale of the character. Throws
 * std::runtime_error for a file that is none or has another count of bones. */
BodyPose read_rest(std::span<const uint8_t> animation, float scale);

/** The places of a resting body alone. */
BodyRest places_of(const BodyPose &rest);

} // namespace df::level
