// SPDX-License-Identifier: GPL-3.0-or-later
#include "body_fit.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace df::level {
namespace {
/** Two directions whose cosine is below this point against each other. */
constexpr float kOpposite = -0.9999f;

/** The bone at the far end of a limb, or kNoBone for one that ends there or has no limb. */
constexpr std::array<int, kBodyBones> kFarEnd = {
    kNoBone,   kNoBone,   kHead,         kLeftArm,   kLeftForearm, kLeftHand,
    kNoBone,   kRightArm, kRightForearm, kRightHand, kNoBone,      kNoBone,
    kLeftShin, kLeftFoot, kNoBone,       kRightShin, kRightFoot,   kNoBone};

/** The bones that every character must have a joint for, in words for the player. */
struct Needed {
    BodyBone bone;
    const char *name;
};
constexpr std::array kNeeded = {Needed{kChest, "spine"},
                                Needed{kHead, "neck"},
                                Needed{kLeftArm, "left shoulder"},
                                Needed{kRightArm, "right shoulder"},
                                Needed{kLeftForearm, "left elbow"},
                                Needed{kRightForearm, "right elbow"},
                                Needed{kLeftHand, "left wrist"},
                                Needed{kRightHand, "right wrist"},
                                Needed{kLeftThigh, "left hip"},
                                Needed{kRightThigh, "right hip"},
                                Needed{kLeftShin, "left knee"},
                                Needed{kRightShin, "right knee"},
                                Needed{kLeftFoot, "left ankle"},
                                Needed{kRightFoot, "right ankle"}};

/** Three numbers of a mesh as a vector of MoTech. */
MoTechVec3 vector_of(const Triple &value) {
    return motech_vec3(value[0], value[1], value[2]);
}
/** A vector of MoTech as three numbers of a mesh. */
Triple triple_of(MoTechVec3 value) {
    return {value.x, value.y, value.z};
}

/** The places of the joints as the character stands straight. */
std::vector<Stand> stand(const MoTechRig &rig) {
    std::vector<Stand> out;
    for (size_t i = 0; i < rig.joint_count; ++i) {
        const MoTechRigJoint &joint = rig.joints[i];
        const Stand above = joint.parent < 0 ? Stand{} : out.at(static_cast<size_t>(joint.parent));
        out.push_back({motech_vec3_add(above.place, motech_quat_rotate(above.turn, joint.position)),
                       motech_quat_normalize(motech_quat_mul(above.turn, joint.rotation))});
    }
    return out;
}

/** The turn that takes one direction to another by the shortest way. */
MoTechQuat shortest(MoTechVec3 from, MoTechVec3 to) {
    const float cosine = motech_vec3_dot(from, to);
    if (cosine < kOpposite) {
        return {0, 0, 1, 0}; // limbs hang or stand, so half a turn about the depth keeps the front
    }
    const MoTechVec3 axis = motech_vec3_cross(from, to);
    return motech_quat_normalize({axis.x, axis.y, axis.z, 1 + cosine});
}

/** Which joint of the character each bone of the game follows, and which bone each joint. */
struct Pairing {
    std::array<int, kBodyBones> joint{};
    std::vector<uint8_t> bone;
};

/** The two bones of a joint of a body, on the left and on the right. */
struct BonePair {
    uint32_t anatomy;
    BodyBone left, right;
};
constexpr std::array kPairs = {BonePair{MOTECH_ANATOMY_NECK, kHead, kHead},
                               BonePair{MOTECH_ANATOMY_CLAVICLE, kLeftClavicle, kRightClavicle},
                               BonePair{MOTECH_ANATOMY_SHOULDER, kLeftArm, kRightArm},
                               BonePair{MOTECH_ANATOMY_ELBOW, kLeftForearm, kRightForearm},
                               BonePair{MOTECH_ANATOMY_WRIST, kLeftHand, kRightHand},
                               BonePair{MOTECH_ANATOMY_HIP, kLeftThigh, kRightThigh},
                               BonePair{MOTECH_ANATOMY_KNEE, kLeftShin, kRightShin},
                               BonePair{MOTECH_ANATOMY_ANKLE, kLeftFoot, kRightFoot}};

/** The bone of a joint of a body on one side, or kNoBone for one that the game does not have. */
int bone_of(uint32_t anatomy, bool left) {
    const auto at = std::ranges::find(kPairs, anatomy, &BonePair::anatomy);
    if (at == kPairs.end()) {
        return kNoBone;
    }
    return left ? at->left : at->right;
}

/** The bone of every bone of the doll, or kNoBone. The first of two spines is the waist. */
std::vector<int> bones_of(const MoTechDoll &doll, const std::vector<Stand> &stands) {
    const auto is_spine = [](const MoTechDollBone &bone) {
        return bone.anatomy == MOTECH_ANATOMY_SPINE;
    };
    bool waist = std::count_if(doll.bones, doll.bones + doll.bone_count, is_spine) > 1;
    std::vector<int> out = {kHips};
    for (size_t i = 1; i < doll.bone_count; ++i) {
        const MoTechDollBone &bone = doll.bones[i];
        if (is_spine(bone)) {
            out.push_back(waist ? kWaist : kChest);
            waist = false;
        } else {
            out.push_back(bone_of(bone.anatomy, stands.at(bone.joint).place.x > 0));
        }
    }
    return out;
}

/** Checks that a character has every joint that a body of the game needs. */
void require_joints(const Pairing &pairs) {
    for (const Needed &needed : kNeeded) {
        if (pairs.joint.at(needed.bone) == kNoBone) {
            throw std::runtime_error(std::string("its ragdoll names no ") + needed.name);
        }
    }
}

/** Pairs the joints of the rig with the bones. A joint that is no bone of the doll moves with the
 *  one above it. */
Pairing pair_up(const MoTechRig &rig, const MoTechDoll &doll, const std::vector<Stand> &stands) {
    Pairing out;
    out.joint.fill(kNoBone);
    const std::vector<int> bodies = bones_of(doll, stands);
    std::vector<int> own(rig.joint_count, kNoBone);
    for (size_t i = 0; i < doll.bone_count; ++i) {
        own.at(doll.bones[i].joint) = bodies[i];
        if (bodies[i] == kNoBone) {
            continue;
        }
        int &joint = out.joint.at(static_cast<size_t>(bodies[i]));
        joint = joint == kNoBone ? static_cast<int>(doll.bones[i].joint) : joint;
    }
    require_joints(out);
    for (size_t i = 0; i < rig.joint_count; ++i) {
        const int above = rig.joints[i].parent;
        const uint8_t with = above < 0 ? uint8_t{kHips} : out.bone.at(static_cast<size_t>(above));
        out.bone.push_back(own[i] == kNoBone ? with : static_cast<uint8_t>(own[i]));
    }
    return out;
}

/** Takes the skin of one bone from the character to the game. */
struct Move {
    MoTechVec3 from{}, to{}; /**< Where the bone turns, in each of the two. */
    MoTechQuat turn{0, 0, 0, 1};
    MoTechVec3 along{0, 1, 0};   /**< The way of the limb in the game, of length 1. */
    float length = 1, girth = 1; /**< How much larger the limb gets along that way and across it. */

    MoTechVec3 place(MoTechVec3 at) const {
        const MoTechVec3 turned = motech_quat_rotate(turn, motech_vec3_sub(at, from));
        const float far = motech_vec3_dot(turned, along);
        const MoTechVec3 across = motech_vec3_sub(turned, motech_vec3_scale(along, far));
        return motech_vec3_add(to, motech_vec3_add(motech_vec3_scale(across, girth),
                                                   motech_vec3_scale(along, far * length)));
    }
};

/** How much larger a resting body is than a character. The size counts from the ankle to the neck,
 *  which every character has. */
float size_of(const Pairing &pairs, const std::vector<Stand> &stands, const BodyRest &rest) {
    const auto height = [&](BodyBone bone) {
        return stands.at(static_cast<size_t>(pairs.joint.at(bone))).place.y;
    };
    const float tall = height(kHead) - height(kLeftFoot);
    if (!(tall > 0)) {
        throw std::runtime_error("its neck is not above its ankle");
    }
    return (rest.at(kHead)[1] - rest.at(kLeftFoot)[1]) / tall;
}

/** The move of every bone. */
std::array<Move, kBodyBones> moves_of(const Pairing &pairs, const std::vector<Stand> &stands,
                                      const BodyRest &rest) {
    const auto source = [&](int bone) {
        return stands.at(static_cast<size_t>(pairs.joint.at(static_cast<size_t>(bone)))).place;
    };
    const auto target = [&](int bone) { return vector_of(rest.at(static_cast<size_t>(bone))); };
    const float size = size_of(pairs, stands, rest);
    std::array<Move, kBodyBones> out{};
    for (int bone = 0; bone < kBodyBones; ++bone) {
        Move &move = out.at(static_cast<size_t>(bone));
        move.length = move.girth = size;
        if (pairs.joint.at(static_cast<size_t>(bone)) == kNoBone) {
            continue; // no joint moves with this bone, so no corner asks for it
        }
        move.from = source(bone);
        move.to = target(bone);
        const int far = kFarEnd.at(static_cast<size_t>(bone));
        if (far == kNoBone) {
            // A hand goes on as its forearm does. A foot, the head and the trunk stay upright.
            if (bone == kLeftHand || bone == kRightHand) {
                move.turn = out.at(static_cast<size_t>(bone) - 1).turn;
            }
            continue;
        }
        const MoTechVec3 had = motech_vec3_sub(source(far), source(bone));
        const MoTechVec3 has = motech_vec3_sub(target(far), target(bone));
        const float before = motech_vec3_length(had);
        if (!(before > 0)) {
            throw std::runtime_error("a limb of its ragdoll has no length");
        }
        move.along = motech_vec3_normalize(has);
        move.length = motech_vec3_length(has) / before;
        if (bone != kChest) { // the trunk stretches and does not lean
            move.turn = shortest(motech_vec3_normalize(had), move.along);
        }
    }
    return out;
}

/** The numbers of a column of a matrix, and where the last column starts. */
constexpr size_t kColumn = 4, kLastColumn = MOTECH_MODEL_MATRIX_FLOATS - kColumn;

/** Takes a point of the bound model into the space of a bone of the skin, or a direction with move
 *  0. The matrix lies column by column. */
MoTechVec3 to_bone(const float (&m)[MOTECH_MODEL_MATRIX_FLOATS], MoTechVec3 v, float move) {
    const auto row = [&](size_t i) {
        const float *at = m + i;
        return at[0] * v.x + at[kColumn] * v.y + at[2 * kColumn] * v.z + at[kLastColumn] * move;
    };
    return motech_vec3(row(0), row(1), row(2));
}
} // namespace

BodyMatch match_body(const MoTechRig &rig, const MoTechDoll &doll, const BodyRest &rest) {
    BodyMatch out;
    out.stands = stand(rig);
    const Pairing pairs = pair_up(rig, doll, out.stands);
    const std::array<Move, kBodyBones> moves = moves_of(pairs, out.stands, rest);
    out.joint = pairs.joint;
    std::ranges::transform(moves, out.turn.begin(), &Move::turn);
    out.size = size_of(pairs, out.stands, rest);
    return out;
}

BodyMesh fit_body(const MoTechRig &rig, const MoTechDoll &doll, const MoTechModel &model,
                  const BodyRest &rest) {
    if (model.bone_count != rig.joint_count) {
        throw std::runtime_error("its skin has other bones than its rig");
    }
    const std::vector<Stand> stands = stand(rig);
    const Pairing pairs = pair_up(rig, doll, stands);
    const std::array<Move, kBodyBones> moves = moves_of(pairs, stands, rest);
    BodyMesh out;
    for (size_t i = 0; i < model.vertex_count; ++i) {
        const MoTechModelVertex &vertex = model.vertices[i];
        const auto &bind = model.bones[vertex.joint].inverse_bind;
        const Stand &joint = stands.at(vertex.joint);
        const uint8_t bone = pairs.bone.at(vertex.joint);
        const Move &move = moves.at(bone);
        const MoTechVec3 place = motech_vec3_add(
            joint.place, motech_quat_rotate(joint.turn, to_bone(bind, vertex.position, 1)));
        const MoTechVec3 normal = motech_quat_rotate(
            move.turn, motech_quat_rotate(joint.turn, to_bone(bind, vertex.normal, 0)));
        out.corners.push_back({triple_of(move.place(place)),
                               triple_of(motech_vec3_normalize(normal)), vertex.u, vertex.v, bone});
    }
    for (size_t p = 0; p < model.part_count; ++p) {
        const MoTechModelPart &part = model.parts[p];
        for (uint32_t i = 0; i < part.index_count; i += kTriangleCorners) {
            const uint32_t *from = model.indices + part.first_index + i;
            out.triangles.push_back(
                {{from[0], from[1], from[2]}, static_cast<int32_t>(part.material)});
        }
    }
    join_bones(out);
    return out;
}
} // namespace df::level
