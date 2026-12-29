// SPDX-License-Identifier: GPL-3.0-or-later
// The anatomy of a made up character of 18 bones, laid into guest memory the way the game lays its
// own: the bone table, the skeleton and its rest pose. Every bone has axes of its own, as an
// animator leaves them. Its ragdoll is hit as hard as the game can, from every side, and no joint
// may go where a body cannot. What is measured are the directions of the bones and never the frames
// of a joint.
#include "boot/game_anatomy.h"
#include "boot/game_bodies.h"
#include "dfs_check.h"
#include "ee/guest.h"
#include "ps2_runtime.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace {
using U = uint32_t;
namespace anatomy = dfs::anatomy;
namespace figure = dfs::figure;

constexpr U kObject = 0x111000, kModel = 0x120000, kBones = 0x121000, kMatrixOf = 0x121100;
constexpr U kSkeleton = 0x121200, kRest = 0x121300, kPartBytes = 80, kRestBytes = 28;
constexpr float kDegree = 3.14159265f / 180.0f;
constexpr MoTechVec3 kUp = {0, 1, 0}, kFront = {0, 0, 1};

/** One bone: its parent and where it stands at rest, x to the left and z to the front. */
struct Bone {
    int parent;
    MoTechVec3 place;
};
/** The bones in the order of the guest. The feet stand under the shins. */
enum : size_t {
    kHips,
    kSpine,
    kChest,
    kClavicleL,
    kArmL,
    kForearmL,
    kHandL,
    kClavicleR,
    kArmR,
    kForearmR,
    kHandR,
    kHead,
    kThighL,
    kShinL,
    kFootL,
    kThighR,
    kShinR,
    kFootR,
    kCount
};
/** A person that rests with hanging arms, its elbows and knees a little bent and its back leaning.
 */
constexpr std::array<Bone, kCount> kPerson = {{
    {-1, {0, 1.08f, 0}},
    {0, {0, 1.12f, 0}},
    {1, {0, 1.2f, 0.03f}},
    {2, {0.07f, 1.49f, 0}},
    {3, {0.23f, 1.48f, 0}},
    {4, {0.23f, 1.2f, -0.05f}},
    {5, {0.23f, 0.92f, 0}},
    {2, {-0.07f, 1.49f, 0}},
    {7, {-0.23f, 1.48f, 0}},
    {8, {-0.23f, 1.2f, -0.05f}},
    {9, {-0.23f, 0.92f, 0}},
    {2, {0, 1.56f, -0.01f}},
    {0, {0.1f, 1.0f, 0.02f}},
    {12, {0.1f, 0.6f, 0.17f}},
    {13, {0.1f, 0.14f, 0.02f}},
    {0, {-0.1f, 1.0f, 0.02f}},
    {15, {-0.1f, 0.6f, 0.17f}},
    {16, {-0.1f, 0.14f, 0.02f}},
}};

template <class T> void put(U at, T value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}

/** The turn around an axis of length one. */
MoTechQuat turn(MoTechVec3 axis, float degrees) {
    const float half = degrees * kDegree / 2, s = std::sin(half);
    return motech_quat(axis.x * s, axis.y * s, axis.z * s, std::cos(half));
}
/** The axes an animator left on a bone: rolled and tilted, another way for each. */
MoTechQuat own_axes(size_t bone) {
    const auto n = static_cast<float>(bone);
    return motech_quat_mul(turn({1, 0, 0}, 37 * n), turn({0, 1, 0}, 71 * n));
}

/** Lays the parts, the bone table and the rest pose of the person into guest memory. */
void lay_out() {
    std::memset(g_ram + kObject, 0, kRest + 0x1000 - kObject);
    put(kObject, kModel);
    put(kObject + 88, kSkeleton);
    put(kObject + 92, kBones);
    put(kSkeleton + 4, kRest);
    put(kBones, kMatrixOf);
    put(kBones + 20, U{kHead});
    put(kBones + 24, U{kHandL});
    put(kBones + 28, U{kHandR});
    put(kModel, U{kCount});
    for (size_t i = 0; i < kCount; ++i) {
        const auto at = static_cast<U>(i);
        const auto linked = [&](size_t from, int parent) {
            const auto found =
                std::find_if(kPerson.begin() + static_cast<std::ptrdiff_t>(from), kPerson.end(),
                             [&](const Bone &b) { return b.parent == parent; });
            return static_cast<int8_t>(found == kPerson.end() ? -1 : found - kPerson.begin());
        };
        const auto child = linked(i + 1, static_cast<int>(i));
        const auto next = i == 0 ? int8_t{-1} : linked(i + 1, kPerson[i].parent);
        put(kModel - U{kCount} * kPartBytes + at * kPartBytes,
            std::array<int8_t, 5>{0, static_cast<int8_t>(i), static_cast<int8_t>(kPerson[i].parent),
                                  child, next});
        put(kMatrixOf + at * 4, at);
        MoTechPose local{kPerson[i].place, own_axes(i)};
        if (i > 0) {
            const auto parent = static_cast<size_t>(kPerson[i].parent);
            local = figure::seen_from({kPerson[parent].place, own_axes(parent)}, local);
        }
        put(kRest + at * kRestBytes, local.position);
        put(kRest + at * kRestBytes + 12, local.rotation);
    }
}

figure::Skeleton skeleton() {
    const auto read = figure::read_skeleton(kModel);
    CHECK(read && read->bones.size() == kCount);
    return read.value_or(figure::Skeleton{});
}

/** How much each bone turns against its parent from the rest, in the space of the character. */
using Turns = std::array<MoTechQuat, kCount>;
Turns still() {
    Turns turns;
    turns.fill(motech_quat_identity());
    return turns;
}
/** A person that dies while it kneels, leans and aims with bent arms. */
Turns aiming() {
    Turns turns = still();
    turns[kSpine] = turn({1, 0, 0}, 15);
    turns[kHead] = turn({0, 1, 0}, 30);
    for (const float side : {1.0f, -1.0f}) {
        const bool left = side > 0;
        turns[left ? kArmL : kArmR] =
            motech_quat_mul(turn({0, 1, 0}, side * 20), turn({1, 0, 0}, -60)); // raised
        turns[left ? kForearmL : kForearmR] = turn({1, 0, 0}, -50);
        turns[left ? kThighL : kThighR] = turn({1, 0, 0}, left ? -70.0f : -10.0f);
        turns[left ? kShinL : kShinR] = turn({1, 0, 0}, 50);
    }
    return turns;
}

/** The bones of a pose in the space of the character. */
std::vector<MoTechPose> posed(const Turns &turns) {
    std::vector<MoTechPose> bones;
    std::vector<MoTechQuat> turned;
    for (size_t i = 0; i < kCount; ++i) {
        if (i == 0) {
            turned.push_back(turns[0]);
            bones.push_back({kPerson[0].place, motech_quat_mul(turns[0], own_axes(0))});
            continue;
        }
        const auto parent = static_cast<size_t>(kPerson[i].parent);
        const MoTechVec3 reach = motech_vec3_sub(kPerson[i].place, kPerson[parent].place);
        turned.push_back(motech_quat_mul(turned[parent], turns[i]));
        bones.push_back(
            {motech_vec3_add(bones[parent].position, motech_quat_rotate(turned[parent], reach)),
             motech_quat_mul(turned[i], own_axes(i))});
    }
    return bones;
}

/** The way a bone goes at rest: to the bone below it, or on along its parent. */
MoTechVec3 way_at_rest(size_t bone) {
    if (bone == kHead || bone == kHips) {
        return kUp;
    }
    const bool leaf = bone == kHandL || bone == kHandR || bone == kFootL || bone == kFootR;
    const size_t from = leaf ? bone - 1 : bone;
    return motech_vec3_normalize(motech_vec3_sub(kPerson[from + 1].place, kPerson[from].place));
}
/** How a bone turned since the rest. */
MoTechQuat since_rest(size_t bone, const MoTechPose &pose) {
    return motech_quat_mul(pose.rotation, motech_quat_inverse(own_axes(bone)));
}
/** The way a bone goes now. */
MoTechVec3 way(size_t bone, const std::vector<MoTechPose> &bones) {
    return motech_quat_rotate(since_rest(bone, bones[bone]), way_at_rest(bone));
}

/** A joint and how far its bone may go to the back and to the front of its parent, in degrees. A
 *  reach of 90 has no bound. The back counts from its rest and all the others from straight. */
struct Bound {
    const char *name;
    size_t bone;
    float back, front;
};
constexpr Bound kBounds[] = {
    {"spine", kSpine, 20, 40},         {"chest", kChest, 20, 40},
    {"neck", kHead, 45, 45},           {"left shoulder", kArmL, 50, 90},
    {"right shoulder", kArmR, 50, 90}, {"left elbow", kForearmL, 3, 90},
    {"right elbow", kForearmR, 3, 90}, {"left hip", kThighL, 20, 90},
    {"right hip", kThighR, 20, 90},    {"left knee", kShinL, 90, 3},
    {"right knee", kShinR, 90, 3},
};
/** What a joint gives for a moment while it is hit, in degrees. */
constexpr float kGive = 6.0f;

/** How far a joint is past its bound, in degrees, below 0 within it. */
float past(const Bound &bound, const std::vector<MoTechPose> &bones) {
    const auto parent = static_cast<size_t>(kPerson[bound.bone].parent);
    // The front of an upper arm or a thigh stands at a right angle to it.
    const MoTechVec3 upper = way_at_rest(parent);
    const bool hinge = bound.front == 3 || bound.back == 3;
    const MoTechVec3 off = hinge ? motech_vec3_scale(upper, upper.z) : motech_vec3(0, 0, 0);
    const MoTechVec3 front = motech_quat_rotate(
        since_rest(parent, bones[parent]), motech_vec3_normalize(motech_vec3_sub(kFront, off)));
    const float forward =
        std::asin(std::clamp(motech_vec3_dot(way(bound.bone, bones), front), -1.0f, 1.0f)) /
        kDegree;
    const bool back = bound.bone == kSpine || bound.bone == kChest;
    const float rest = back ? std::asin(way_at_rest(bound.bone).z) / kDegree : 0.0f;
    return std::max(rest - forward - bound.back, forward - rest - bound.front);
}

/** The body of each bone, a capsule from the bone along its way. */
std::vector<MoTechPose> bodies_of(const std::vector<MoTechPose> &bones) {
    std::vector<MoTechPose> limbs;
    for (size_t i = 0; i < bones.size(); ++i) {
        const MoTechVec3 y = way(i, bones);
        const MoTechVec3 aside =
            std::fabs(y.x) < 0.5f ? motech_vec3(1, 0, 0) : motech_vec3(0, 0, 1);
        const MoTechVec3 z = motech_vec3_normalize(motech_vec3_cross(aside, y));
        limbs.push_back({motech_vec3_add(bones[i].position, motech_vec3_scale(y, 0.1f)),
                         figure::rotation_of(motech_vec3_cross(y, z), y, z)});
    }
    return limbs;
}

/** The joints of a person that starts from a pose. */
struct Doll {
    std::vector<std::string> names;
    std::vector<MoTechPose> limbs, held; // the bodies, and each bone as its body sees it
    std::vector<MoTechRagdollJoint> joints;
};
Doll make_doll(const std::vector<MoTechPose> &bones) {
    std::string why;
    const auto body = anatomy::read(kObject, skeleton(), why);
    CHECK(body && why.empty());
    Doll doll;
    doll.limbs = bodies_of(bones);
    doll.joints.resize(kCount);
    for (size_t i = 0; i < kCount; ++i) {
        doll.names.push_back("bone" + std::to_string(i));
        doll.held.push_back(figure::seen_from(doll.limbs[i], bones[i]));
        MoTechRagdollJoint &joint = doll.joints[i];
        joint.parent = kPerson[i].parent;
        joint.body.shape = MOTECH_SHAPE_CAPSULE;
        joint.body.motion = MOTECH_MOTION_FREE;
        joint.body.size = {0.05f, 0.05f, 0};
        joint.body.position = doll.limbs[i].position;
        joint.body.rotation = doll.limbs[i].rotation;
        joint.body.mass = 4;
        if (body && i > 0) {
            const anatomy::Tie tie{i, static_cast<size_t>(joint.parent), *body, bones, doll.limbs};
            CHECK(anatomy::bind(tie, joint));
            CHECK(motech_joint_check(doll.joints.data(), i) == MOTECH_OK);
        }
    }
    for (size_t i = 0; i < kCount; ++i) {
        doll.joints[i].bone = doll.names[i].c_str();
    }
    return doll;
}

/** Hits one bone at its end and its parent the other way, for some ticks, and notes how far every
 *  joint gives. */
void hit(MoTechPhysicsWorld *world, const Doll &doll, size_t bone, MoTechVec3 push,
         std::array<float, std::size(kBounds)> &worst) {
    const MoTechPhysicsApi &api = dfs::bodies::plugin();
    const MoTechRagdollDesc desc{doll.joints.data(), doll.joints.size()};
    MoTechRagdollId id = 0;
    CHECK(api.ragdoll_create(world, &desc, &id) == MOTECH_OK);
    const auto parent = static_cast<size_t>(kPerson[bone].parent);
    MoTechBodyId lower = 0, upper = 0;
    CHECK(api.ragdoll_bone(world, id, doll.names[bone].c_str(), &lower) == MOTECH_OK);
    CHECK(api.ragdoll_bone(world, id, doll.names[parent].c_str(), &upper) == MOTECH_OK);
    constexpr int kTicks = 5;
    std::vector<MoTechPose> limbs(kCount), bones(kCount);
    for (int tick = 0; tick < kTicks; ++tick) {
        CHECK(api.ragdoll_pose(world, id, limbs.data(), limbs.size()) == MOTECH_OK);
        const MoTechVec3 end = motech_vec3_add(
            limbs[bone].position, motech_quat_rotate(limbs[bone].rotation, {0, 0.1f, 0}));
        CHECK(api.body_impulse(world, lower, push, &end) == MOTECH_OK);
        CHECK(api.body_impulse(world, upper, motech_vec3_scale(push, -1), nullptr) == MOTECH_OK);
        CHECK(api.step(world) == MOTECH_OK);
        CHECK(api.ragdoll_pose(world, id, limbs.data(), limbs.size()) == MOTECH_OK);
        for (size_t i = 0; i < kCount; ++i) {
            bones[i] = figure::within(limbs[i], doll.held[i]);
        }
        for (size_t i = 0; i < worst.size(); ++i) {
            worst[i] = std::max(worst[i], past(kBounds[i], bones));
        }
    }
    CHECK(api.ragdoll_destroy(world, id) == MOTECH_OK);
}

/** The hits of one pose cost the most of this file, so each share of the joints is a case. */
constexpr size_t kShares = 4;

/** Every joint of a share takes every direction, from a pose, and no joint at all may give. */
void no_joint_goes_the_wrong_way(const char *name, const Turns &turns, size_t share) {
    constexpr float kKick = 5.0f; // the most speed the game lets one push add
    const MoTechPhysicsApi &api = dfs::bodies::plugin();
    MoTechPhysicsConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechPhysicsConfig);
    config.tick_rate = {60, MOTECH_NS_PER_SECOND};
    config.max_bodies = kCount;
    config.max_ragdolls = 1;
    config.threads = 1;
    config.max_speed = 32;
    config.max_spin = 20;
    config.max_kick = kKick;
    config.rest_speed = 0.05f;
    config.rest_seconds = 0.5f;
    config.state_bytes = 65536;
    config.collision_steps = 1;
    MoTechPhysicsWorld *world = nullptr;
    CHECK(api.world_create(api.self, &config, &world) == MOTECH_OK);
    if (!world) {
        return;
    }
    const std::vector<MoTechPose> bones = posed(turns);
    const Doll doll = make_doll(bones);
    std::array<float, std::size(kBounds)> worst;
    worst.fill(-180);
    for (size_t hurt = share; hurt < std::size(kBounds); hurt += kShares) {
        for (int d = 0; d < 27; ++d) {
            const MoTechVec3 raw{float(d % 3 - 1), float(d / 3 % 3 - 1), float(d / 9 - 1)};
            if (d != 13) { // the middle is no direction
                hit(world, doll, kBounds[hurt].bone,
                    motech_vec3_scale(motech_vec3_normalize(raw), kKick * 4), worst);
            }
        }
    }
    for (size_t i = 0; i < worst.size(); ++i) {
        std::printf("anatomy: %s, the %s went %.2f degrees past its reach\n", name, kBounds[i].name,
                    double(worst[i]));
        CHECK(worst[i] <= kGive);
    }
    api.world_destroy(world);
}

/** Every bone gets its joint from the bone table and the tree, and its side from the rest pose. */
void the_guest_names_every_bone() {
    lay_out();
    std::string why;
    const auto body = anatomy::read(kObject, skeleton(), why);
    CHECK(body && body->size() == kCount);
    if (!body) {
        return;
    }
    constexpr std::array<uint32_t, kCount> joints = {
        0,
        MOTECH_ANATOMY_SPINE,
        MOTECH_ANATOMY_SPINE,
        MOTECH_ANATOMY_CLAVICLE,
        MOTECH_ANATOMY_SHOULDER,
        MOTECH_ANATOMY_ELBOW,
        MOTECH_ANATOMY_WRIST,
        MOTECH_ANATOMY_CLAVICLE,
        MOTECH_ANATOMY_SHOULDER,
        MOTECH_ANATOMY_ELBOW,
        MOTECH_ANATOMY_WRIST,
        MOTECH_ANATOMY_NECK,
        MOTECH_ANATOMY_HIP,
        MOTECH_ANATOMY_KNEE,
        MOTECH_ANATOMY_ANKLE,
        MOTECH_ANATOMY_HIP,
        MOTECH_ANATOMY_KNEE,
        MOTECH_ANATOMY_ANKLE,
    };
    for (size_t i = 0; i < kCount; ++i) {
        CHECK((*body)[i].anatomy == joints[i]);
        CHECK((*body)[i].side == (kPerson[i].place.x < 0 ? -1.0f : 1.0f));
        CHECK(std::fabs(motech_quat_dot((*body)[i].rest, own_axes(i))) > 0.9999f);
    }
}

/** A knee that rests bent to the front is no knee of the guest, so it is not bound. */
void a_backward_rest_is_refused() {
    lay_out();
    std::string why;
    auto body = anatomy::read(kObject, skeleton(), why);
    CHECK(body);
    if (!body) {
        return;
    }
    const std::vector<MoTechPose> bones = posed(still()), limbs = bodies_of(bones);
    MoTechRagdollJoint joint{};
    CHECK(anatomy::bind({kShinL, kThighL, *body, bones, limbs}, joint));
    // The whole person turned about, as a skeleton that looks the other way would be.
    for (anatomy::Bone &bone : *body) {
        bone.rest = motech_quat_mul(turn(kUp, 180), bone.rest);
    }
    CHECK(!anatomy::bind({kShinL, kThighL, *body, bones, limbs}, joint));
    CHECK(!anatomy::bind({kForearmR, kArmR, *body, bones, limbs}, joint));
}

/** What the guest does not tell is named, and nothing is guessed. */
void a_missing_part_is_named() {
    const auto says = [](auto &&harm) {
        lay_out();
        harm();
        std::string why;
        CHECK(!anatomy::read(kObject, skeleton(), why));
        return why;
    };
    CHECK(says([] { put(kObject + 92, U{0}); }) == "the bone table names no head or no hands");
    CHECK(says([] { put(kBones + 20, U{99}); }) == "the bone table names no head or no hands");
    CHECK(says([] { put(kBones + 24, U{kChest}); }) == "a hand hangs on no arm");
    CHECK(says([] { put(kBones + 28, U{kHandL}); }) == "a hand hangs on no arm");
    CHECK(says([] { put(kBones + 24, U{kForearmL}); }) == "a bone belongs to no limb");
    const char *const no_rest = "the skeleton has no rest pose";
    CHECK(says([] { put(kObject + 88, U{0}); }) == no_rest);
    CHECK(says([] { put(kSkeleton + 4, U{0}); }) == no_rest);
    CHECK(says([] { put(kMatrixOf + 5 * 4, U{6}); }) == no_rest);
    CHECK(says([] { put(kRest + 5 * kRestBytes + 12, std::nanf("")); }) == no_rest);
    CHECK(says([] { put(kRest + 5 * kRestBytes + 12, std::array<float, 4>{}); }) == no_rest);
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    g_ram = ram.data();
    CaseGroup cases(argc, argv);
    cases.run("the_guest_names_every_bone", the_guest_names_every_bone);
    cases.run("a_backward_rest_is_refused", a_backward_rest_is_refused);
    cases.run("a_missing_part_is_named", a_missing_part_is_named);
    lay_out();
    for (size_t share = 0; share < kShares; ++share) {
        cases.run("hit_as_it_stands",
                  [&] { no_joint_goes_the_wrong_way("standing", still(), share); });
        cases.run("hit_as_it_aims",
                  [&] { no_joint_goes_the_wrong_way("aiming", aiming(), share); });
    }
    g_ram = nullptr;
    return test_finish();
}
