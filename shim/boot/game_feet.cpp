// SPDX-License-Identifier: GPL-3.0-or-later
// Two bone inverse kinematics over the characters of the guest, through the Animation plugin of
// MoTech. A character stands on the height of its prop, which is zero in its own space.
#include "boot/game_feet.h"
#include "boot/game_bodies.h"
#include "boot/game_figure.h"
#include "g_public.h"
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include <motech_ozz.h>
}

namespace dfs::feet {
namespace {
using figure::Affine;
using figure::Skeleton;

/** How far a limb end sinks before it is lifted, in meters. */
constexpr float kSunk = 0.005f;
/** The sine below which a limb counts as straight, times the lengths of its bones. */
constexpr float kStraight = 1e-3f;
/** A straight limb bends forward. A character looks along z, so its bend turns around minus x. */
constexpr MoTechVec3 kForward = {0, 0, 1}, kStraightAxis = {-1, 0, 0};

/** Two bones and the end they carry. */
struct Limb {
    size_t start, middle, end;
};
/** A skeleton the plugin knows, with the parents it was made from. */
struct Known {
    std::vector<int32_t> parents;
    MoTechSkeletonId id = 0;
};
/** What the solver keeps. None of it changes a result, so no saved state holds it. */
struct Feet {
    bool on = false;
    GameBodyHooks before;
    std::map<uint32_t, Known> known; // by model
};
Feet g_feet;

/** Throws when a MoTech call did not succeed. */
void require(int status, const char *what) {
    if (status < 0) {
        throw std::runtime_error(std::string(what) + ": " + motech_status_name(status));
    }
}

/** Creates a skeleton of the plugin with the parents of the bones. The solver reads only those. */
MoTechSkeletonId create_skeleton(const std::vector<int32_t> &parents) {
    std::vector<std::string> names;
    for (size_t i = 0; i < parents.size(); ++i) {
        names.push_back("bone" + std::to_string(i));
    }
    std::vector<MoTechSkeletonJoint> joints;
    for (size_t i = 0; i < parents.size(); ++i) {
        joints.push_back({names[i].c_str(), parents[i], {{0, 0, 0}, {0, 0, 0, 1}, {1, 1, 1}}});
    }
    const MoTechSkeletonDesc desc{joints.data(), joints.size()};
    MoTechSkeletonId id = 0;
    require(plugin().skeleton_create(plugin().self, &desc, &id), "Cannot create a skeleton");
    return id;
}

/** Gives the skeleton of a model. A level may put another model at the same address. */
MoTechSkeletonId skeleton_of(uint32_t model, const Skeleton &skeleton) {
    std::vector<int32_t> parents;
    for (const figure::Bone &bone : skeleton.bones) {
        parents.push_back(bone.parent);
    }
    Known &known = g_feet.known[model];
    if (known.id != 0 && known.parents == parents) {
        return known.id;
    }
    if (known.id != 0) {
        require(plugin().skeleton_destroy(plugin().self, known.id), "Cannot free a skeleton");
        known.id = 0;
    }
    known.id = create_skeleton(parents);
    known.parents = std::move(parents);
    return known.id;
}

/** Finds every bone without a child that hangs on two more. */
std::vector<Limb> limbs_of(const Skeleton &skeleton) {
    std::vector<bool> carries(skeleton.bones.size());
    for (const figure::Bone &bone : skeleton.bones) {
        if (bone.parent >= 0) {
            carries[static_cast<size_t>(bone.parent)] = true;
        }
    }
    std::vector<Limb> limbs;
    for (size_t end = 0; end < skeleton.bones.size(); ++end) {
        const int middle = skeleton.bones[end].parent;
        const int start = middle < 0 ? -1 : skeleton.bones[static_cast<size_t>(middle)].parent;
        if (!carries[end] && start >= 0) {
            limbs.push_back({static_cast<size_t>(start), static_cast<size_t>(middle), end});
        }
    }
    return limbs;
}

/** Reads the bones of an object in the space of the character. Empty when one cannot be read. */
std::vector<MoTechPose> read_bones(uint32_t object, const Skeleton &skeleton) {
    std::vector<MoTechPose> bones;
    for (const figure::Bone &bone : skeleton.bones) {
        const auto m = figure::read_matrix(object, bone.matrix);
        if (!m || !figure::inverse(*m)) {
            return {};
        }
        bones.push_back(figure::pose_of(*m));
    }
    return bones;
}

/** Gives every bone in the space of its parent. */
std::vector<MoTechTransform> local_pose(const Skeleton &skeleton,
                                        const std::vector<MoTechPose> &bones) {
    std::vector<MoTechTransform> pose;
    for (size_t i = 0; i < bones.size(); ++i) {
        const int parent = skeleton.bones[i].parent;
        if (parent < 0) {
            pose.push_back({bones[i].position, bones[i].rotation, {1, 1, 1}});
            continue;
        }
        const MoTechPose &from = bones[static_cast<size_t>(parent)];
        const MoTechQuat back = motech_quat_inverse(from.rotation);
        pose.push_back({motech_quat_rotate(back, motech_vec3_sub(bones[i].position, from.position)),
                        motech_quat_normalize(motech_quat_mul(back, bones[i].rotation)),
                        {1, 1, 1}});
    }
    return pose;
}

/** Gives every bone of a pose in the space of the character. */
std::vector<MoTechPose> place_pose(const Skeleton &skeleton,
                                   const std::vector<MoTechTransform> &pose) {
    std::vector<MoTechPose> bones;
    for (size_t i = 0; i < pose.size(); ++i) {
        const int parent = skeleton.bones[i].parent;
        if (parent < 0) {
            bones.push_back({pose[i].position, pose[i].rotation});
            continue;
        }
        const MoTechPose &from = bones[static_cast<size_t>(parent)];
        bones.push_back(
            {motech_vec3_add(from.position, motech_quat_rotate(from.rotation, pose[i].position)),
             motech_quat_normalize(motech_quat_mul(from.rotation, pose[i].rotation))});
    }
    return bones;
}

/** Describes the bend that puts the end of a limb on the floor right above or below it. */
MoTechTwoBoneIk bend_of(const Limb &limb, const std::vector<MoTechPose> &bones) {
    const MoTechPose &middle = bones[limb.middle];
    const MoTechVec3 end = bones[limb.end].position;
    const MoTechVec3 up = motech_vec3_sub(bones[limb.start].position, middle.position);
    const MoTechVec3 down = motech_vec3_sub(end, middle.position);
    const MoTechVec3 across = motech_vec3_cross(up, down);
    const float size = motech_vec3_length(up) * motech_vec3_length(down);
    const bool straight = motech_vec3_length(across) <= kStraight * size;
    const MoTechVec3 axis = straight ? kStraightAxis : motech_vec3_normalize(across);

    MoTechTwoBoneIk ik{};
    ik.start = static_cast<uint32_t>(limb.start);
    ik.middle = static_cast<uint32_t>(limb.middle);
    ik.end = static_cast<uint32_t>(limb.end);
    ik.target = {end.x, 0, end.z};
    // The middle stays on the side it is on, seen from the line between start and end.
    ik.pole = straight ? kForward
                       : motech_vec3_normalize(motech_vec3_scale(motech_vec3_add(up, down), -1));
    ik.middle_axis =
        motech_vec3_normalize(motech_quat_rotate(motech_quat_inverse(middle.rotation), axis));
    ik.soften = 1;
    ik.weight = 1;
    return ik;
}

/** Marks a bone and all that hang on it. */
void mark_below(const Skeleton &skeleton, size_t start, std::vector<bool> &moved) {
    moved[start] = true;
    for (size_t i = start + 1; i < moved.size(); ++i) {
        const int parent = skeleton.bones[i].parent;
        if (parent >= 0 && moved[static_cast<size_t>(parent)]) {
            moved[i] = true;
        }
    }
}

/** Lifts every limb end that sank below the floor. The end keeps the way it points. */
void plant(uint32_t object) {
    const auto model = figure::peek<uint32_t>(object + figure::kObjectModel);
    const auto skeleton = model ? figure::read_skeleton(*model) : std::nullopt;
    if (!skeleton) {
        return;
    }
    std::vector<MoTechPose> bones = read_bones(object, *skeleton);
    if (bones.empty()) {
        return;
    }
    std::vector<bool> moved(bones.size());
    for (const Limb &limb : limbs_of(*skeleton)) {
        if (bones[limb.end].position.y >= -kSunk) {
            continue;
        }
        const MoTechQuat points = bones[limb.end].rotation;
        const MoTechTwoBoneIk ik = bend_of(limb, bones);
        std::vector<MoTechTransform> pose = local_pose(*skeleton, bones);
        require(plugin().two_bone_ik(plugin().self, skeleton_of(*model, *skeleton), &ik,
                                     pose.data(), pose.size()),
                "Cannot bend a limb");
        const MoTechPose carrier = place_pose(*skeleton, pose)[limb.middle];
        pose[limb.end].rotation =
            motech_quat_normalize(motech_quat_mul(motech_quat_inverse(carrier.rotation), points));
        bones = place_pose(*skeleton, pose);
        mark_below(*skeleton, limb.start, moved);
    }
    std::vector<std::optional<Affine>> places(bones.size());
    bool any = false;
    for (size_t i = 0; i < bones.size(); ++i) {
        if (moved[i]) {
            places[i] = figure::matrix_of(bones[i]);
            any = true;
        }
    }
    if (any) {
        figure::move_bones(object, *skeleton, places);
    }
}

/** Hears that the guest rebuilt the matrices of a character. A ragdoll has its own floor. */
void on_pose(uint32_t object, uint32_t prop) {
    if (g_feet.before.posed) {
        g_feet.before.posed(object, prop);
    }
    if (!bodies::moves(object)) {
        plant(object);
    }
}
} // namespace

const MoTechAnimationApi &plugin() {
    static MoTechOzz *const ozz = [] {
        MoTechOzz *made = nullptr;
        require(motech_ozz_create(&made), "Cannot start the animation");
        return made;
    }();
    return *motech_ozz_api(ozz);
}

void start() {
    stop();
    g_feet.before = game_body_hooks();
    g_feet.on = true;
    GameBodyHooks hooks = g_feet.before;
    hooks.posed = on_pose;
    game_set_body_hooks(hooks);
}

void stop() {
    if (!g_feet.on) {
        return;
    }
    game_set_body_hooks(g_feet.before);
    for (const auto &[model, known] : g_feet.known) {
        require(plugin().skeleton_destroy(plugin().self, known.id), "Cannot free a skeleton");
    }
    g_feet = {};
}
} // namespace dfs::feet
