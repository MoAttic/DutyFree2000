// SPDX-License-Identifier: GPL-3.0-or-later
// Ragdolls over the characters of the guest. The guest keeps a tree of parts in front of each model
// and one 4 by 4 matrix per part, for row vectors, in the space of the character. Only plain
// arithmetic and square roots are used here, so every machine of a match gets the same bits.
#include "boot/game_bodies.h"
#include "boot/game_anatomy.h"
#include "boot/game_botplayer.h"
#include "boot/game_corpses.h"
#include "boot/game_figure.h"
#include "boot/game_impulse.h"
#include "boot/game_level.h"
#include "ee/guest.h"
#include "ee/guest_parts.h"
#include "g_public.h"
#include "sys/sys_report.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

extern "C" {
#include <motech/death_handoff.h>
#include <motech/ragdoll.h>
#include <motech_jolt.h>
}

namespace dfs::bodies {
using namespace dfs::figure;
namespace {
// ---- where the guest keeps a character, the same in all three editions
/** From a character: its state, its prop, and the state that a dead one has. */
constexpr uint32_t kCharacterState = 0xa9c, kCharacterProp = 3020;
/** From a character: the number of the weapon it holds, which the kill statistics count. */
constexpr uint32_t kCharacterWeapon = 260;
/** The body part the guest names for a head. */
constexpr uint32_t kHeadPart = 11;
constexpr uint32_t kDeadState = 16;
/** From a prop: its object. */
constexpr uint32_t kPropObject = 32;
/** From an object: the number of the animation that plays. */
constexpr uint32_t kObjectAnimation = 96;

// ---- how a limb is shaped, in meters, kilograms and radians
constexpr float kThinnest = 0.04f, kThickest = 0.14f, kThickness = 0.25f;
constexpr float kShortest = 0.05f, kLeafShare = 0.5f, kLoneLimb = 0.2f, kStraightest = 0.01f;
/** Half the straight part of the shortest capsule, which is the least the engine takes of a bone.
 */
constexpr float kLeastHalf = 0.02f;
constexpr float kDensity = 1000.0f, kLightest = 0.5f, kHeaviest = 25.0f;
constexpr float kPi = 3.14159265358979f, kHalf = 0.5f;
constexpr float kJointFriction = 2.0f;
constexpr float kFriction = 0.8f, kBounce = 0.05f, kDamping = 0.1f, kSpinDamping = 0.3f;
// ---- the world
constexpr float kGravity = -9.81f, kMaxSpeed = 32.0f, kMaxSpin = 20.0f, kMaxKick = 5.0f;
constexpr float kRestSpeed = 0.05f, kRestSeconds = 0.5f;
/** Every bone of every ragdoll and the one body of the level. */
constexpr uint32_t kWorldBodies = static_cast<uint32_t>(kMaxBodies * kMaxBones + 1);
constexpr size_t kWorldStateMebibytes = 4;
constexpr size_t kWorldStateBytes = kWorldStateMebibytes << guest::kMebibyteShift;
/** The most threads that step the world, the guest thread included. Any number gives equal bits,
 * and a heap of ragdolls that falls at once needs them to stay near its tick. */
constexpr uint32_t kMostThreads = 4;
/** A cluster of dead ragdolls is put to sleep when each has lain this long, in seconds, with no
 * bone faster than this, in meters a second. Two ragdolls whose roots lie this near, in meters, may
 * touch and belong to one cluster. Each ragdoll that has lain long enough asks for this again after
 * this many seconds, since a look at every bone in every tick costs as much as the sleep saves. */
constexpr float kSettleSeconds = 3.0f, kSettleSpeed = 0.5f, kClusterReach = 4.0f;
constexpr float kSettleAgain = 0.25f;
/** The collision bits of the limbs. A limb touches the level and the limbs of other ragdolls. The
 * engine keeps the bones of one ragdoll apart. */
constexpr uint16_t kLimbGroup = 1u << 1;
/** The farthest a body and an anchor may lie, on one axis, for the engine to hold them. */
constexpr float kPlaceMost = 1.0e7f, kAnchorMost = 1.0e6f;
/** Ticks a kill has to turn its character dead, and ticks an unseen pose is kept. */
constexpr uint32_t kDyingTicks = 60, kPoseTicks = 120;
/** A corpse stands this near the character it copies, in meters. */
constexpr float kSameSpot = 0.05f;
/** Ticks a pose stays where its character is. The guest gives no pose while a bot is not shown, and
 *  an older pose would start a ragdoll where the character no longer stands. */
constexpr uint32_t kFreshTicks = 6;
/** How long a death fades, its struck limb goes limp and a flinch lasts. A ragdoll lands 0.1 s
 * after its release, so the fades leave the body and even the struck limb most of its strength
 * there. */
constexpr uint32_t kDeathTicks = 75, kDeathLimbTicks = 30, kFlinchTicks = 18;
/** The strength a flinch starts at, and the motors of the drive: their frequency, damping and
 *  greatest torque in newton meters. */
constexpr float kFlinchStrength = 0.15f, kDriveHertz = 6.0f, kDriveDamping = 1.0f,
                kDriveTorque = 150.0f;
constexpr MoTechCharacterBlendConfig kBlend{kDeathTicks,     kDeathLimbTicks, kFlinchTicks,
                                            kFlinchStrength, kDriveHertz,     kDriveDamping,
                                            kDriveTorque};
/** The release marks of the death clips, just before each body is down for good. They are the
 *  release_s of data/death_clips.tsv, which says how they were measured. */
constexpr MoTechDeathMark kReleases[] = {
    {471, 1.17}, {472, 0.37}, {509, 1.13}, {510, 0.37}, {566, 1.07}, {567, 1.58}, {568, 1.85},
    {569, 0.55}, {570, 0.62}, {571, 1.00}, {572, 1.05}, {573, 0.87}, {574, 0.57}, {575, 0.98},
    {576, 3.30}, {577, 0.63}, {578, 3.70}, {579, 1.97}, {580, 1.67}, {581, 0.85}, {582, 3.37},
    {583, 1.78}, {584, 3.37}, {585, 1.78}, {587, 1.05}, {588, 1.58}, {589, 1.83}, {590, 1.60},
    {591, 0.83}, {592, 0.77}, {593, 0.98}, {594, 1.10}, {595, 0.55}, {596, 0.65}, {597, 0.95},
    {598, 4.08}, {599, 3.62}, {600, 1.93}, {601, 1.65}, {602, 0.52}, {603, 3.32}, {604, 1.75},
    {605, 3.33}, {606, 1.75},
};
constexpr MoTechDeathProfile kDeathMarks{kReleases, std::size(kReleases)};
/** No marks, for a body that lets go at the time MoTech gives a clip without one. */
constexpr MoTechDeathProfile kNoMarks{nullptr, 0};
/** The speed, in meters a second, that the highest bone gets at a death so that no body stays
 *  standing. */
constexpr float kTopple = 0.6f;
/** What a refused call of the blend says. */
constexpr const char *kNoBlend = "Cannot blend";
/** A shot comes from this far above the feet of the shooter and may pass the body by this much. */
constexpr float kEyeHeight = 1.3f, kPast = 0.5f;

/** Gives a rotation whose y axis is a direction of length one. */
MoTechQuat along(MoTechVec3 y) {
    const MoTechVec3 aside = std::fabs(y.x) < kHalf ? motech_vec3(1, 0, 0) : motech_vec3(0, 0, 1);
    const MoTechVec3 z = motech_vec3_normalize(motech_vec3_cross(aside, y));
    return rotation_of(motech_vec3_cross(y, z), y, z);
}

/** The last two poses of a living character, which a ragdoll starts from, and the last two places
 *  its prop was heard at. Idle is the age of the poses, quiet that of the places. */
struct Track {
    uint32_t object = 0, model = 0, idle = kPoseTicks, quiet = kPoseTicks;
    std::vector<MoTechPose> before, now;
    MoTechVec3 was{}, at{};
};
/** One ragdoll and the character it moves. */
struct Body {
    uint32_t character = 0, prop = 0, object = 0, model = 0, age = 0;
    bool dead = false; // the guest has put the character into its dead state
    MoTechRagdollId ragdoll = 0;
    std::vector<MoTechPose> bones;     // each bone as its limb sees it
    std::vector<MoTechPose> animation; // where the running animation puts each limb
    std::vector<int32_t> parents;
    std::vector<float> masses;
    MoTechCharacterBlend blend{};
    int32_t struck = -1; // the joint of the last hit
    uint32_t part = 0;   // the body part of that hit
    uint32_t since = 0;  // the ticks since that hit
    uint32_t lain = 0;   // the ticks it has lain dead and undisturbed
    // Once the ragdoll moves a corpse, character is zero and these name the dead one it left, which
    // shows the same pose until it starts a new life.
    uint32_t former_character = 0, former_prop = 0, former_object = 0;
};
/** An explosion that lives. Quiet counts the ticks since it was last heard. */
struct Blast {
    uint32_t particle = 0, quiet = 0;
    MoTechVec3 centre{};
    float radius = 0;
};
/** Where a killer stood and what they held as they killed. */
struct Shot {
    bool seen = false; // another character killed, and from is where the shot started
    MoTechVec3 from{};
    int32_t weapon = -1;
};
/** A death that still follows its clip. Its ragdoll is made at the release mark, and is thrown by
 *  what the kill found. */
struct Dying {
    uint32_t character = 0, prop = 0, object = 0, model = 0;
    uint32_t ticks = 0; // since the tick of the death
    bool dead = false;  // the guest has put the character into its dead state
    Shot shot;
    int32_t struck = -1; // the joint of the hit that killed
    uint32_t part = 0;   // the body part of that hit
    bool blasted = false;
    Blast blast; // the explosion that reached it, when blasted
};
/** A level mesh the world holds. It lives as long as the world, since a saved state may name it. */
struct Level {
    level::Mesh mesh;
    MoTechMeshId id = 0;
};
/** Everything between two ticks. */
struct Bodies {
    MoTechPhysicsWorld *world = nullptr;
    MoTechTickRate rate{};
    uint32_t settle = 0, again = 0; // the ticks of kSettleSeconds and kSettleAgain
    bool listening = false;
    std::vector<Track> tracks;
    std::vector<Body> list;
    std::vector<Dying> dying; // in the order of the deaths
    std::vector<Level> levels;
    std::vector<Blast> blasts;
    std::vector<corpses::Corpse> corpses; // in the order of the deaths
    int fade = kDefaultCorpseFade;        // the seconds of keep_corpses
    bool looked = false;                  // the level was read in this tick
    MoTechBodyId ground = 0; // the body of the level that stands, zero before it is first read
    uint32_t standing = 0;   // one more than the place of its mesh in levels
};
Bodies g_bodies;

/** Throws when a MoTech call did not succeed. */
void require(int status, const char *what) {
    if (status < 0) {
        throw std::runtime_error(std::string(what) + ": " + motech_status_name(status));
    }
}

/** Reads the bones of an object in the space of the level. Empty when one cannot be read. */
std::vector<MoTechPose> level_poses(uint32_t object, const Skeleton &skeleton,
                                    const Affine &place) {
    std::vector<MoTechPose> poses;
    for (const Bone &bone : skeleton.bones) {
        const auto m = read_matrix(object, bone.matrix);
        if (!m || !inverse(*m)) {
            return {};
        }
        poses.push_back(pose_of(then(*m, place)));
    }
    return poses;
}

/** The capsule of one bone: its direction, its length and its body in the level. */
struct Limb {
    MoTechVec3 direction;
    float length;
    MoTechPose body;
};

/** Points every bone that has children towards the farthest one. */
void reach_children(const Skeleton &skeleton, const std::vector<MoTechPose> &poses,
                    std::vector<Limb> &limbs) {
    for (size_t i = 1; i < poses.size(); ++i) {
        const auto parent = static_cast<size_t>(skeleton.bones[i].parent);
        const MoTechVec3 reach = motech_vec3_sub(poses[i].position, poses[parent].position);
        const float length = motech_vec3_length(reach);
        if (length > limbs[parent].length && length > kStraightest) {
            limbs[parent].direction = motech_vec3_scale(reach, 1.0f / length);
            limbs[parent].length = length;
        }
    }
}

/** Tells whether a point lies within a distance of another on every axis. False for no number. */
bool within_reach(MoTechVec3 point, float most) {
    return std::fabs(point.x) <= most && std::fabs(point.y) <= most && std::fabs(point.z) <= most;
}

/** Ends a limb that no child holds where it meets the level, so a foot or a hand does not start on
 *  the far side of a floor or a wall. */
void stop_at_level(Limb &limb, MoTechVec3 from) {
    const bool anchorable = limb.length > 0 && limb.length <= kAnchorMost;
    if (!anchorable || !within_reach(from, kPlaceMost)) {
        return; // the checks of the ragdoll name such a bone
    }
    const MoTechRay ray{from, limb.direction, limb.length, kWorldGroup};
    MoTechRayHit hit{};
    const int status = plugin().raycast(g_bodies.world, &ray, &hit);
    require(status, "Cannot look for the level");
    if (status > 0) {
        limb.length = hit.distance;
    }
}

/** The way a bone without a child goes now. At rest a head goes up and any other bone goes on along
 *  its parent, and the bone has turned since then. */
MoTechVec3 leaf_direction(const std::vector<anatomy::Bone> &body, size_t bone, size_t parent,
                          const std::vector<MoTechPose> &poses, MoTechVec3 parent_direction) {
    const MoTechQuat back = motech_quat_inverse(poses[parent].rotation);
    const MoTechVec3 along =
        body[bone].anatomy == MOTECH_ANATOMY_NECK
            ? motech_vec3(0, 1, 0)
            : motech_quat_rotate(body[parent].rest, motech_quat_rotate(back, parent_direction));
    const MoTechVec3 held = motech_quat_rotate(motech_quat_inverse(body[bone].rest), along);
    return motech_vec3_normalize(motech_quat_rotate(poses[bone].rotation, held));
}

/** Shapes every bone from its origin towards its farthest child. A bone without a child goes the
 *  way its anatomy says, as far as the level lets it. */
std::vector<Limb> shape_limbs(const Skeleton &skeleton, const std::vector<anatomy::Bone> &body,
                              const std::vector<MoTechPose> &poses) {
    std::vector<Limb> limbs(poses.size(), Limb{motech_vec3(0, 1, 0), 0, {}});
    reach_children(skeleton, poses, limbs);
    for (size_t i = 0; i < limbs.size(); ++i) {
        Limb &limb = limbs[i];
        const int parent = skeleton.bones[i].parent;
        if (limb.length == 0) {
            if (parent >= 0) {
                const auto above = static_cast<size_t>(parent);
                const Limb &from = limbs[above];
                limb.direction = leaf_direction(body, i, above, poses, from.direction);
                limb.length = from.length * kLeafShare;
            }
            limb.length = limb.length > 0 ? limb.length : kLoneLimb;
            stop_at_level(limb, poses[i].position);
        }
        limb.length = std::max(limb.length, kShortest);
        const MoTechVec3 half = motech_vec3_scale(limb.direction, limb.length * kHalf);
        limb.body = {motech_vec3_add(poses[i].position, half), along(limb.direction)};
    }
    return limbs;
}

/** Describes the body of a limb. */
MoTechBodyDesc describe(const Limb &limb) {
    const float radius = std::clamp(limb.length * kThickness, kThinnest, kThickest);
    MoTechBodyDesc desc{};
    desc.shape = MOTECH_SHAPE_CAPSULE;
    desc.motion = MOTECH_MOTION_FREE;
    desc.size = {radius, std::max(limb.length * kHalf - radius, kLeastHalf), 0};
    desc.position = limb.body.position;
    desc.rotation = limb.body.rotation;
    desc.mass = std::clamp(kDensity * kPi * radius * radius * limb.length, kLightest, kHeaviest);
    desc.friction = kFriction;
    desc.bounce = kBounce;
    desc.damping = kDamping;
    desc.spin_damping = kSpinDamping;
    desc.group = kLimbGroup;
    desc.mask = kWorldGroup | kLimbGroup;
    desc.fast = 1;
    return desc;
}

/** Joins every limb to its parent at the origin of its bone, the way its anatomy lets it bend. A
 * bone that cannot be bound keeps no anatomy, so the checks of the ragdoll name it. */
std::vector<MoTechRagdollJoint> join(const Skeleton &skeleton, const std::vector<Limb> &limbs,
                                     const std::vector<anatomy::Bone> &body,
                                     const std::vector<MoTechPose> &poses,
                                     const std::vector<std::string> &names) {
    std::vector<MoTechPose> places;
    for (const Limb &limb : limbs) {
        places.push_back(limb.body);
    }
    std::vector<MoTechRagdollJoint> joints(limbs.size());
    for (size_t i = 0; i < limbs.size(); ++i) {
        MoTechRagdollJoint &joint = joints[i];
        joint.bone = names[i].c_str();
        joint.parent = skeleton.bones[i].parent;
        joint.body = describe(limbs[i]);
        joint.friction_torque = kJointFriction;
        if (joint.parent < 0) {
            continue;
        }
        const anatomy::Tie tie{i, static_cast<size_t>(joint.parent), body, poses, places};
        if (!anatomy::bind(tie, joint)) {
            joint.anatomy = 0;
        }
    }
    return joints;
}

/** The body of one bone of a ragdoll. */
MoTechBodyId bone_of(const Body &body, size_t index) {
    MoTechBodyId id = 0;
    const std::string name = "bone" + std::to_string(index);
    require(plugin().ragdoll_bone(g_bodies.world, body.ragdoll, name.c_str(), &id),
            "Cannot find a bone");
    return id;
}

/** Where the limbs of a ragdoll are now. */
std::vector<MoTechPose> limbs_of(const Body &body) {
    std::vector<MoTechPose> limbs(body.bones.size());
    require(plugin().ragdoll_pose(g_bodies.world, body.ragdoll, limbs.data(), limbs.size()),
            "Cannot read a ragdoll");
    return limbs;
}

/** Where a bone is, how fast it goes and whether it sleeps. */
MoTechBodyState state_of(MoTechBodyId id) {
    MoTechBodyState state{};
    require(plugin().body_state(g_bodies.world, id, &state), "Cannot read a bone");
    return state;
}

/** Puts every bone of a ragdoll to sleep where it lies, or wakes it. */
void rest(const Body &body, bool asleep) {
    for (size_t i = 0; i < body.bones.size(); ++i) {
        const MoTechBodyId id = bone_of(body, i);
        MoTechBodyState state = state_of(id);
        if (state.resting != (asleep ? 1u : 0u)) {
            state.resting = asleep ? 1 : 0;
            require(plugin().body_set_state(g_bodies.world, id, &state), "Cannot rest a bone");
        }
    }
}

/** Tells whether two ragdolls with these roots lie near enough to touch. */
bool may_touch(MoTechVec3 a, MoTechVec3 b) {
    return motech_vec3_length(motech_vec3_sub(a, b)) <= kClusterReach;
}

/** Takes a ragdoll out of the world. The ones that may lie on it wake up and fall. */
void remove(size_t index) {
    const MoTechVec3 root = limbs_of(g_bodies.list[index])[0].position;
    require(plugin().ragdoll_destroy(g_bodies.world, g_bodies.list[index].ragdoll),
            "Cannot remove a ragdoll");
    g_bodies.list.erase(g_bodies.list.begin() + static_cast<std::ptrdiff_t>(index));
    for (Body &other : g_bodies.list) {
        if (may_touch(root, limbs_of(other)[0].position)) {
            other.lain = 0;
            rest(other, false);
        }
    }
}

/** Takes out a ragdoll so that a new one gets its place: the oldest one that moves no corpse,
 *  since a corpse without its ragdoll shows the guest's pose again, else the oldest one. */
void make_room() {
    const auto found = std::find_if(g_bodies.list.begin(), g_bodies.list.end(),
                                    [](const Body &b) { return b.character != 0; });
    remove(found == g_bodies.list.end() ? 0 : static_cast<size_t>(found - g_bodies.list.begin()));
}

/** Gives the place of a mesh among the levels of the world, which takes it in when it is new. */
uint32_t level_of(level::Mesh &&mesh) {
    const auto found = std::find_if(g_bodies.levels.begin(), g_bodies.levels.end(),
                                    [&](const Level &l) { return level::same(l.mesh, mesh); });
    if (found != g_bodies.levels.end()) {
        return static_cast<uint32_t>(found - g_bodies.levels.begin());
    }
    const MoTechLevelMesh desc{mesh.vertices.data(), mesh.indices.data(), mesh.surfaces.data(),
                               static_cast<uint32_t>(mesh.vertices.size()),
                               static_cast<uint32_t>(mesh.surfaces.size())};
    MoTechMeshId id = 0;
    require(plugin().mesh_create(g_bodies.world, &desc, &id), "Cannot take in the level");
    g_bodies.levels.push_back({std::move(mesh), id});
    return static_cast<uint32_t>(g_bodies.levels.size() - 1);
}

/** Makes the level of the guest the one the world holds. The ragdolls of another level go with it.
 *  False when the guest's level cannot be read. */
bool stand_level() {
    std::string why;
    auto mesh = level::read_mesh(why);
    if (!mesh) {
        dfs_write_text(stderr, "bodies: no ragdoll, %s\n", why.c_str());
        return false;
    }
    if (g_bodies.ground != 0 && level::same(g_bodies.levels[g_bodies.standing - 1].mesh, *mesh)) {
        return true;
    }
    while (!g_bodies.list.empty()) {
        remove(g_bodies.list.size() - 1);
    }
    if (g_bodies.ground != 0) {
        require(plugin().body_destroy(g_bodies.world, g_bodies.ground), "Cannot remove the level");
    }
    const uint32_t place = level_of(std::move(*mesh));
    MoTechBodyDesc desc{};
    desc.shape = MOTECH_SHAPE_MESH;
    desc.motion = MOTECH_MOTION_FIXED;
    desc.mesh = g_bodies.levels[place].id;
    desc.rotation = motech_quat_identity();
    desc.friction = kFriction;
    desc.bounce = kBounce;
    desc.group = kWorldGroup;
    desc.mask = kLimbGroup;
    require(plugin().body_create(g_bodies.world, &desc, &g_bodies.ground), "Cannot lay the level");
    g_bodies.standing = place + 1;
    return true;
}

/** Names the first check a bone fails, null when it passes every one. */
const char *failed_check(const std::vector<MoTechRagdollJoint> &joints,
                         const MoTechRagdollEntry &entry, size_t i) {
    MoTechRagdollJoint probe = joints[i];
    const MoTechRagdollEntry one{entry.previous + i, entry.current + i, 1, entry.tick_rate,
                                 entry.max_spin};
    if (motech_ragdoll_enter(&one, &probe, 1) != MOTECH_OK) {
        return "motech_ragdoll_enter";
    }
    const MoTechRagdollDesc upto{joints.data(), i + 1};
    if (motech_ragdoll_validate(&upto) != MOTECH_OK) {
        return "motech_ragdoll_validate";
    }
    if (!within_reach(joints[i].body.position, kPlaceMost)) {
        return "engine_can_hold";
    }
    if (i > 0) {
        if (!within_reach(joints[i].parent_frame.position, kAnchorMost) ||
            !within_reach(joints[i].child_frame.position, kAnchorMost)) {
            return "anchors_fit";
        }
    }
    return nullptr;
}

/** Reports a ragdoll the physics will not take, with the first bone and the check it fails. */
void report_refusal(const std::vector<MoTechRagdollJoint> &joints, const std::vector<Limb> &limbs,
                    const MoTechRagdollEntry &entry) {
    for (size_t i = 0; i < joints.size(); ++i) {
        if (const char *check = failed_check(joints, entry, i)) {
            const MoTechPose &from = entry.previous[i], &to = entry.current[i];
            dfs_write_text(
                stderr,
                "bodies: ragdoll refused at bone %zu (%s) by %s, length %g m, previous %g %g %g "
                "turn %g %g %g %g, current %g %g %g turn %g %g %g %g\n",
                i, joints[i].bone, check, double(limbs[i].length), double(from.position.x),
                double(from.position.y), double(from.position.z), double(from.rotation.x),
                double(from.rotation.y), double(from.rotation.z), double(from.rotation.w),
                double(to.position.x), double(to.position.y), double(to.position.z),
                double(to.rotation.x), double(to.rotation.y), double(to.rotation.z),
                double(to.rotation.w));
            return;
        }
    }
    dfs_write_text(stderr,
                   "bodies: ragdoll of %zu bones refused by ragdoll_create, every bone passes "
                   "each check\n",
                   joints.size());
}

/** Creates the ragdoll of a living character from its last two poses, and takes the place of the
 *  oldest one when it may. A character whose shape the physics refuses moves the way the guest
 *  shows, and so does one that gets no place. */
Body *raise(Body body, const Track &track, const Skeleton &skeleton, bool may_evict) {
    if (!stand_level()) {
        return nullptr;
    }
    if (!may_evict && g_bodies.list.size() >= kMaxBodies) {
        return nullptr;
    }
    std::string why;
    const auto known = anatomy::read(body.object, skeleton, why);
    if (!known) {
        dfs_write_text(stderr, "bodies: no ragdoll, %s\n", why.c_str());
        return nullptr;
    }
    const std::vector<Limb> limbs = shape_limbs(skeleton, *known, track.now);
    std::vector<std::string> names;
    std::vector<MoTechPose> before, now;
    for (size_t i = 0; i < limbs.size(); ++i) {
        names.push_back("bone" + std::to_string(i));
        const MoTechPose bone = seen_from(limbs[i].body, track.now[i]);
        body.bones.push_back(bone);
        now.push_back(limbs[i].body);
        before.push_back(within(track.before[i], seen_from(track.now[i], limbs[i].body)));
    }
    auto joints = join(skeleton, limbs, *known, track.now, names);
    body.animation = now;
    for (const MoTechRagdollJoint &joint : joints) {
        body.parents.push_back(joint.parent);
        body.masses.push_back(joint.body.mass);
    }
    require(motech_character_blend_init(&body.blend, 1), "Cannot set up a blend");
    const MoTechRagdollEntry entry{before.data(), now.data(), now.size(), g_bodies.rate, kMaxSpin};
    int status = motech_ragdoll_enter(&entry, joints.data(), joints.size());
    if (status == MOTECH_OK) {
        // Only a ragdoll that can start may take the place of the oldest one.
        if (g_bodies.list.size() >= kMaxBodies) {
            make_room();
        }
        const MoTechRagdollDesc desc{joints.data(), joints.size()};
        status = plugin().ragdoll_create(g_bodies.world, &desc, &body.ragdoll);
    }
    if (status == MOTECH_ERR_INVALID) {
        report_refusal(joints, limbs, entry);
        return nullptr;
    }
    require(status, "Cannot create a ragdoll");
    return &g_bodies.list.emplace_back(std::move(body));
}

/** Finds the poses of an object. */
Track *track_of(uint32_t object) {
    const auto found = std::find_if(g_bodies.tracks.begin(), g_bodies.tracks.end(),
                                    [&](const Track &t) { return t.object == object; });
    return found == g_bodies.tracks.end() ? nullptr : &*found;
}

/** Finds the poses of an object, or starts them. */
Track &track_for(uint32_t object) {
    if (Track *found = track_of(object)) {
        return *found;
    }
    Track &made = g_bodies.tracks.emplace_back();
    made.object = object;
    return made;
}

/** Notes where the prop of a character stands. */
void note_place(Track &track, MoTechVec3 at) {
    track.was = track.quiet <= kFreshTicks ? track.at : at;
    track.at = at;
    track.quiet = 0;
}

/** Poses a character that has no fresh pose, this frame and the one before, where its prop stands
 *  and where it stood. Empty when the guest cannot pose it. */
std::optional<Track> posed_now(uint32_t object, const Affine &place, const Track *seen,
                               const GamePose &pose) {
    const auto model = peek<uint32_t>(object + kObjectModel);
    const auto skeleton = model ? read_skeleton(*model) : std::nullopt;
    if (!skeleton || !pose) {
        return {};
    }
    Affine prior = place;
    if (seen && seen->quiet <= kFreshTicks) {
        const bool heard = motech_vec3_length(motech_vec3_sub(seen->at, place.origin)) == 0;
        prior.origin = heard ? seen->was : seen->at;
    }
    Track track;
    track.object = object;
    track.model = *model;
    const auto read = [&](std::vector<MoTechPose> &into, float frames, const Affine &where) {
        return pose(object, frames, [&] { into = level_poses(object, *skeleton, where); });
    };
    const bool posed = read(track.now, 0, place) && read(track.before, -1, prior);
    if (!posed || track.now.empty() || track.before.size() != track.now.size()) {
        return {};
    }
    return track;
}

/** The ragdoll of a character, null when it has none. */
Body *body_of(uint32_t character) {
    const auto found = std::find_if(g_bodies.list.begin(), g_bodies.list.end(), [&](const Body &b) {
        return character != 0 && b.character == character;
    });
    return found == g_bodies.list.end() ? nullptr : &*found;
}

/** Makes the ragdoll of a character. A character without a fresh pose, as a bot that no viewport
 *  shows, is posed now. Null when it cannot be posed or gets no ragdoll. */
Body *embody(uint32_t character, const GamePose &pose, bool may_evict) {
    const auto prop = peek<uint32_t>(character + kCharacterProp);
    const auto object = prop ? peek<uint32_t>(*prop + kPropObject) : std::nullopt;
    const auto place = object ? placement(*prop) : std::nullopt;
    if (!place) {
        return nullptr;
    }
    const Track *track = track_of(*object);
    std::optional<Track> made;
    if (!track || track->idle > kFreshTicks) {
        made = posed_now(*object, *place, track, pose);
        track = made ? &*made : nullptr;
    }
    const auto skeleton = track ? read_skeleton(track->model) : std::nullopt;
    if (!skeleton || skeleton->bones.size() != track->now.size()) {
        return nullptr;
    }
    Body body;
    body.character = character;
    body.prop = *prop;
    body.object = *object;
    body.model = track->model;
    return raise(std::move(body), *track, *skeleton, may_evict);
}

/** The rig of a ragdoll. */
MoTechCharacterRig rig_of(const Body &body) {
    return {body.parents.data(), static_cast<uint32_t>(body.parents.size())};
}

/** The blend of a ragdoll with the pose of its animation. */
MoTechCharacterFrame frame_of(const Body &body, const MoTechCharacterRig &rig) {
    MoTechBodyId root = 0;
    if (body.blend.phase == MOTECH_CHARACTER_ALIVE) {
        root = bone_of(body, 0);
    }
    return {&rig, &kBlend, &body.blend, body.animation.data(), root};
}

/** Where a shot of a character starts. Empty for none. */
std::optional<MoTechVec3> eye_of(uint32_t character) {
    const auto prop = character ? peek<uint32_t>(character + kCharacterProp) : std::nullopt;
    const auto place = prop ? placement(*prop) : std::nullopt;
    if (!place) {
        return {};
    }
    return motech_vec3_add(place->origin, motech_vec3(0, kEyeHeight, 0));
}

/** The row of the weapon a character holds. */
std::optional<impulse::Weapon> weapon_of(uint32_t character) {
    const auto number = character ? peek<int32_t>(character + kCharacterWeapon) : std::nullopt;
    return number ? impulse::weapon(*number) : std::nullopt;
}

/** Shoots a ragdoll from a place, at its head or its first bone, and gives the joint struck. -1
 *  when the shooter stands inside it. */
int32_t shoot(const Body &body, MoTechVec3 from, uint32_t part, float magnitude) {
    const std::vector<MoTechPose> limbs = limbs_of(body);
    size_t aim = 0;
    for (size_t i = 1; part == kHeadPart && i < limbs.size(); ++i) {
        aim = limbs[i].position.y > limbs[aim].position.y ? i : aim;
    }
    const MoTechVec3 to = motech_vec3_sub(limbs[aim].position, from);
    const float far = motech_vec3_length(to);
    if (!(far > kStraightest && far <= kPlaceMost)) {
        return -1;
    }
    const MoTechRay ray{from, motech_vec3_scale(to, 1.0f / far), far + kPast, kLimbGroup};
    MoTechRayHit hit{};
    const int status = plugin().raycast(g_bodies.world, &ray, &hit);
    require(status, "Cannot aim a shot");
    const bool own = status > 0 && hit.ragdoll == body.ragdoll;
    if (magnitude > 0 && own) {
        require(motech_physics_hit_impulse(&plugin(), g_bodies.world, &ray, magnitude, &hit),
                "Cannot push a limb");
    } else if (magnitude > 0) {
        // Something else is in the way of the ray, and the guest says the shot landed here.
        require(plugin().body_impulse(g_bodies.world, bone_of(body, aim),
                                      motech_vec3_scale(ray.direction, magnitude), nullptr),
                "Cannot push a limb");
    }
    return own ? hit.joint : static_cast<int32_t>(aim);
}

/** Gives the whole of a ragdoll a speed away from a place, a share of it upwards. */
void shove(const Body &body, MoTechVec3 from, float speed, float lift) {
    const MoTechVec3 to = motech_vec3_sub(limbs_of(body)[0].position, from);
    const MoTechVec3 flat = motech_vec3(to.x, 0, to.z);
    const float far = motech_vec3_length(flat);
    if (!(speed > 0 && far > kStraightest && far <= kPlaceMost)) {
        return;
    }
    const MoTechVec3 way = motech_vec3_normalize(
        motech_vec3_add(motech_vec3_scale(flat, 1.0f / far), motech_vec3(0, lift, 0)));
    for (size_t i = 0; i < body.masses.size(); ++i) {
        require(plugin().body_impulse(g_bodies.world, bone_of(body, i),
                                      motech_vec3_scale(way, speed * body.masses[i]), nullptr),
                "Cannot push a body");
    }
}

/** How far a blast throws. */
float reach_of(const Blast &blast) {
    return std::clamp(blast.radius * impulse::kBlastReach, impulse::kBlastNearest,
                      impulse::kBlastFarthest);
}

/** Throws every bone of a ragdoll away from a blast that reaches it. */
void launch(Body &body, const Blast &blast, float strength) {
    std::vector<MoTechBodyId> bones;
    for (size_t i = 0; i < body.masses.size(); ++i) {
        bones.push_back(bone_of(body, i));
    }
    const MoTechBlast push{blast.centre, motech_vec3(0, 1, 0), reach_of(blast),
                           strength,     impulse::kBlastLift,  impulse::kBlastMost};
    const int thrown =
        motech_physics_blast_impulse(&plugin(), g_bodies.world, &push, bones.data(), bones.size());
    require(thrown, "Cannot throw a body");
    if (thrown > 0) {
        body.lain = 0;
    }
}

/** Tells whether an explosion reaches a place. */
bool reaches(const Blast &blast, MoTechVec3 place) {
    return motech_vec3_length(motech_vec3_sub(place, blast.centre)) < reach_of(blast);
}

/** The living explosion that a place lies in, null for none. */
const Blast *blast_at(MoTechVec3 place) {
    for (const Blast &blast : g_bodies.blasts) {
        if (reaches(blast, place)) {
            return &blast;
        }
    }
    return nullptr;
}

/** The share of its push that a shot still gives a body released this many ticks after its death. A
 *  clip that runs on past the time of one without a mark shows the push itself. */
float push_share(uint32_t ticks) {
    uint32_t whole = 0;
    require(motech_death_release_ticks(&kNoMarks, 0, g_bodies.rate, &whole), "Cannot time a push");
    return ticks > whole ? static_cast<float>(whole) / static_cast<float>(ticks) : 1.0f;
}

/** Throws a dying ragdoll. An explosion that reaches it throws it, else a shot pushes it with the
 *  weapon of its killer. Gives the joint that was struck, -1 when none is known. */
int32_t strike(Body &body, const Dying &death) {
    const auto weapon = impulse::weapon(death.shot.weapon);
    int32_t joint = death.struck; // the hit of this kill came first
    const Blast *blast = death.blasted ? &death.blast : blast_at(limbs_of(body)[0].position);
    if (blast) {
        launch(body, *blast, weapon && weapon->blast > 0 ? weapon->blast : impulse::kWorldBlast);
    } else if (weapon && death.shot.seen) {
        const float share = push_share(death.ticks);
        if (joint < 0) {
            joint = shoot(body, death.shot.from, death.part, weapon->limb * share);
        }
        shove(body, death.shot.from, weapon->speed * share, weapon->lift);
    }
    return joint;
}

/** The part of a vector along the floor. */
MoTechVec3 flat(MoTechVec3 v) {
    return motech_vec3(v.x, 0, v.z);
}

/** The way a dying body tips: away from its killer, else along the floor by the way it stands. */
MoTechVec3 tip_of(const Body &body, const Shot &shot) {
    const MoTechPose &root = body.animation[0];
    if (shot.seen) {
        const MoTechVec3 away = flat(motech_vec3_sub(root.position, shot.from));
        if (within_reach(away, kPlaceMost) && motech_vec3_length(away) > kStraightest) {
            return motech_vec3_normalize(away);
        }
    }
    // The two axes stand at right angles, so the longer one along the floor is never short.
    const MoTechVec3 x = flat(motech_quat_rotate(root.rotation, motech_vec3(1, 0, 0)));
    const MoTechVec3 z = flat(motech_quat_rotate(root.rotation, motech_vec3(0, 0, 1)));
    return motech_vec3_normalize(motech_vec3_length(x) > motech_vec3_length(z) ? x : z);
}

/** Lets a new ragdoll go where its character is, with the motion of its clip, and tips it over. */
void release(const Body &body, const Shot &shot) {
    std::vector<MoTechBodyId> bones;
    for (size_t i = 0; i < body.bones.size(); ++i) {
        bones.push_back(bone_of(body, i));
    }
    const MoTechCharacterRig rig = rig_of(body);
    const MoTechCharacterFrame frame = frame_of(body, rig);
    const MoTechCharacterWorld world{&plugin(), g_bodies.world};
    const MoTechCharacterRelease way{
        bones.data(), static_cast<uint32_t>(bones.size()), state_of(bones[0]).velocity,
        motech_vec3_scale(tip_of(body, shot), kTopple), motech_vec3(0, 1, 0)};
    require(motech_character_blend_release(&frame, &world, &way), "Cannot release a ragdoll");
}

/** Makes the ragdoll of a death at its release, from the last two poses of its clip, and throws
 *  it. A character that cannot be posed keeps the death the guest shows. */
void fall(const Dying &death, const GamePose &pose) {
    Body *body = embody(death.character, pose, true);
    if (!body) {
        return;
    }
    release(*body, death.shot); // before the pushes, which add to the motion it gives
    const int32_t joint = strike(*body, death);
    const MoTechCharacterRig rig = rig_of(*body);
    require(motech_character_blend_kill(&body->blend, &rig, joint), "Cannot start a death");
    body->age = death.ticks;
    body->dead = death.dead;
}

/** The death of a character that still follows its clip, null when it has none. */
const Dying *dying_of(uint32_t character) {
    const auto found = std::find_if(g_bodies.dying.begin(), g_bodies.dying.end(),
                                    [&](const Dying &d) { return d.character == character; });
    return found == g_bodies.dying.end() ? nullptr : &*found;
}

/** What a kill finds of its killer. A character that killed themself has none. */
Shot shot_of(uint32_t killer, uint32_t victim) {
    Shot shot;
    if (killer == victim) {
        return shot;
    }
    const auto eye = eye_of(killer);
    const auto number = killer ? peek<int32_t>(killer + kCharacterWeapon) : std::nullopt;
    shot.seen = eye.has_value();
    shot.from = eye.value_or(motech_vec3(0, 0, 0));
    shot.weapon = number.value_or(-1);
    return shot;
}

/** Holds a death until its release, while the guest plays its clip. A character that no viewport
 *  shows has no clip to follow, so it falls at once. */
void hold(Dying death, const GamePose &pose) {
    const auto prop = peek<uint32_t>(death.character + kCharacterProp);
    const auto object = prop ? peek<uint32_t>(*prop + kPropObject) : std::nullopt;
    const auto model = object ? peek<uint32_t>(*object + kObjectModel) : std::nullopt;
    if (!model) {
        return;
    }
    death.prop = *prop;
    death.object = *object;
    death.model = *model;
    const Track *track = track_of(*object);
    if (!track || track->idle > kFreshTicks) {
        fall(death, pose);
        return;
    }
    if (const Blast *blast = blast_at(track->now[0].position)) {
        death.blasted = true;
        death.blast = *blast;
    }
    g_bodies.dying.push_back(death);
}

/** Hears of a kill and starts the death of the victim. A flinch ends here, so the clip shows. */
void on_kill(uint32_t killer, uint32_t victim, const GamePose &pose) {
    const Body *body = body_of(victim);
    const bool fallen = body && body->blend.phase != MOTECH_CHARACTER_ALIVE;
    if (fallen || dying_of(victim)) {
        return;
    }
    Dying death;
    death.character = victim;
    death.shot = shot_of(killer, victim);
    if (body) {
        if (body->since == 0) {
            death.struck = body->struck;
            death.part = body->part;
        }
        remove(static_cast<size_t>(body - g_bodies.list.data()));
    }
    hold(death, pose);
}

/** Tells whether a death still follows its clip. An explosion throws the body, so it does not wait
 *  for the clip to land. Once no viewport shows the clip, its last pose is the last one a ragdoll
 *  can start from, so the body lets go while that pose is fresh. */
bool follows(const Dying &death, uint32_t clip) {
    const MoTechDeathProfile &marks = death.blasted ? kNoMarks : kDeathMarks;
    MoTechDeathStage stage = MOTECH_DEATH_CLIP;
    require(motech_death_stage(&marks, clip, g_bodies.rate, death.ticks, &stage),
            "Cannot time a death");
    const Track *track = track_of(death.object);
    return stage == MOTECH_DEATH_CLIP && track && track->idle < kFreshTicks;
}

/** Moves a death by one tick. True once it is over: its ragdoll took it, or its victim is gone. */
bool passed(Dying &death) {
    const auto state = peek<uint32_t>(death.character + kCharacterState);
    const auto prop = peek<uint32_t>(death.character + kCharacterProp);
    const auto object = prop ? peek<uint32_t>(*prop + kPropObject) : std::nullopt;
    const auto model = object ? peek<uint32_t>(*object + kObjectModel) : std::nullopt;
    const auto clip = object ? peek<uint32_t>(*object + kObjectAnimation) : std::nullopt;
    const bool same = prop == death.prop && object == death.object && model == death.model;
    const bool gone = !state || !same || !clip;
    if (gone) {
        return true;
    }
    if (death.dead && *state != kDeadState) {
        return true; // the victim lives again
    }
    death.dead = death.dead || *state == kDeadState;
    if (follows(death, *clip)) {
        ++death.ticks;
        return false;
    }
    fall(death, {});
    return true;
}

/** Moves every death that follows its clip by one tick. */
void follow_clips() {
    for (size_t i = 0; i < g_bodies.dying.size();) {
        if (passed(g_bodies.dying[i])) {
            g_bodies.dying.erase(g_bodies.dying.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

/** Hears of a hit. The struck limb is pushed and goes weak for a moment. A hit that kills has its
 *  kill to say the rest, and the dead are left to their death. */
void on_hit(uint32_t shooter, uint32_t victim, uint32_t part) {
    const auto weapon = shooter != victim ? weapon_of(shooter) : std::nullopt;
    const auto from = shooter != victim ? eye_of(shooter) : std::nullopt;
    const auto state = peek<uint32_t>(victim + kCharacterState);
    const bool unarmed = !weapon || !from || weapon->limb <= 0;
    if (unarmed || !state || *state == kDeadState) {
        return;
    }
    if (dying_of(victim)) {
        return; // the kill said the rest
    }
    Body *body = body_of(victim);
    if (body && body->blend.phase != MOTECH_CHARACTER_ALIVE) {
        return;
    }
    if (!body) {
        body = embody(victim, {}, false);
    }
    if (!body) {
        return;
    }
    const int32_t joint = shoot(*body, *from, part, weapon->limb);
    if (joint < 0) {
        return;
    }
    const MoTechCharacterRig rig = rig_of(*body);
    require(motech_character_blend_hit(&body->blend, &rig, &kBlend, joint),
            "Cannot start a flinch");
    body->struck = joint;
    body->part = part;
    body->since = 0;
}

/** Hears of an explosion in every tick it lives. A new one throws the ragdolls that lie there. */
void on_blast(uint32_t particle, const float *centre, float radius) {
    const Blast heard{particle, 0, motech_vec3(centre[0], centre[1], centre[2]), radius};
    const bool sized = radius > 0 && radius <= kPlaceMost;
    if (!within_reach(heard.centre, kPlaceMost) || !sized) {
        return;
    }
    const auto known = std::find_if(g_bodies.blasts.begin(), g_bodies.blasts.end(),
                                    [&](const Blast &b) { return b.particle == particle; });
    if (known != g_bodies.blasts.end()) {
        *known = heard;
        return;
    }
    g_bodies.blasts.push_back(heard);
    for (Body &body : g_bodies.list) {
        launch(body, heard, impulse::kWorldBlast);
    }
    for (Dying &death : g_bodies.dying) {
        const Track *track = track_of(death.object);
        if (track && !track->now.empty() && reaches(heard, track->now[0].position)) {
            death.blasted = true;
            death.blast = heard;
        }
    }
}

/** Notes the pose of a living character. */
void follow(uint32_t object, uint32_t prop) {
    botplayer::heard(prop, true);
    const auto model = peek<uint32_t>(object + kObjectModel);
    const auto place = placement(prop);
    if (!model || !place) {
        return;
    }
    const auto skeleton = read_skeleton(*model);
    auto poses = skeleton ? level_poses(object, *skeleton, *place) : std::vector<MoTechPose>{};
    if (poses.empty()) {
        return;
    }
    Track &track = track_for(object);
    const bool known =
        track.model == *model && track.now.size() == poses.size() && track.idle <= kFreshTicks;
    track.before = known ? std::move(track.now) : poses;
    track.now = std::move(poses);
    track.model = *model;
    track.idle = 0;
    note_place(track, place->origin);
}

/** Hears that the guest moved a character without posing it. */
void on_moved(uint32_t object, uint32_t prop) {
    botplayer::heard(prop, false);
    if (const auto place = placement(prop)) {
        note_place(track_for(object), place->origin);
    }
}

/** Writes the blend of a ragdoll over the pose the guest just made of an object. A dead character
 *  takes the ragdoll, and a living one only where a limb is weak. */
void lay(const Body &body, uint32_t object, const Skeleton &skeleton, const Affine &place) {
    const auto back = inverse(place);
    if (!back) {
        return;
    }
    const std::vector<MoTechPose> limbs = limbs_of(body);
    std::vector<MoTechPose> drawn(limbs.size());
    std::vector<float> strengths(limbs.size());
    const MoTechCharacterRig rig = rig_of(body);
    const MoTechCharacterFrame frame = frame_of(body, rig);
    require(motech_character_blend_pose(&frame, limbs.data(), drawn.data()), kNoBlend);
    require(motech_character_blend_strengths(&frame, strengths.data()), kNoBlend);
    std::vector<std::optional<Affine>> places(limbs.size());
    for (size_t i = 0; i < limbs.size(); ++i) {
        if (body.blend.phase == MOTECH_CHARACTER_DEAD || strengths[i] < 1) {
            places[i] = then(matrix_of(within(drawn[i], body.bones[i])), *back);
        }
    }
    move_bones(object, skeleton, places);
}

/** Takes the pose the guest just made as the target of a ragdoll, and draws the blend over it. */
void blend_over(Body &body) {
    const auto place = placement(body.prop);
    const auto skeleton = read_skeleton(body.model);
    if (!place || !skeleton || skeleton->bones.size() != body.bones.size()) {
        return;
    }
    const std::vector<MoTechPose> poses = level_poses(body.object, *skeleton, *place);
    if (poses.size() == body.bones.size()) {
        const MoTechPose origin{{0, 0, 0}, motech_quat_identity()};
        for (size_t i = 0; i < poses.size(); ++i) {
            body.animation[i] = within(poses[i], seen_from(body.bones[i], origin));
        }
    }
    lay(body, body.object, *skeleton, *place);
}

/** Tells whether the character a ragdoll left for its corpse is still the dead one. */
bool shows_former(const Body &body) {
    const bool dead = body.former_character != 0 &&
                      peek<uint32_t>(body.former_character + kCharacterState) == kDeadState &&
                      peek<uint32_t>(body.former_character + kCharacterProp) == body.former_prop;
    return dead && peek<uint32_t>(body.former_prop + kPropObject) == body.former_object;
}

/** Draws the ragdoll of a corpse over the dead character it was copied from. */
void lay_former(const Body &body) {
    const auto place = placement(body.former_prop);
    const auto skeleton = read_skeleton(body.model);
    if (place && skeleton && skeleton->bones.size() == body.bones.size()) {
        lay(body, body.former_object, *skeleton, *place);
    }
}

/** Hears that the guest rebuilt the matrices of a character. */
void on_pose(uint32_t object, uint32_t prop) {
    const auto body = std::find_if(g_bodies.list.begin(), g_bodies.list.end(),
                                   [&](const Body &b) { return b.object == object; });
    if (body != g_bodies.list.end()) {
        if (body->blend.phase == MOTECH_CHARACTER_ALIVE) {
            follow(object, prop);
        }
        blend_over(*body);
        return;
    }
    const auto left = std::find_if(g_bodies.list.begin(), g_bodies.list.end(), [&](const Body &b) {
        return b.former_object == object && shows_former(b);
    });
    if (left != g_bodies.list.end()) {
        lay_former(*left);
    } else {
        follow(object, prop);
    }
}

/** Tells whether a ragdoll of a dead character is the one a corpse at a place was copied from. */
bool copied_to(const Body &body, const corpses::Corpse &corpse, MoTechVec3 at) {
    if (body.blend.phase != MOTECH_CHARACTER_DEAD || body.character == 0 ||
        body.model != corpse.model) {
        return false;
    }
    const auto place = placement(body.prop);
    return place && motech_vec3_length(motech_vec3_sub(place->origin, at)) < kSameSpot;
}

/** Makes the ragdoll of a death that the guest copies into a corpse before its release. */
void fall_copied(const corpses::Corpse &corpse, MoTechVec3 at) {
    const auto found =
        std::find_if(g_bodies.dying.begin(), g_bodies.dying.end(), [&](const Dying &d) {
            const auto place = placement(d.prop);
            return d.model == corpse.model && place &&
                   motech_vec3_length(motech_vec3_sub(place->origin, at)) < kSameSpot;
        });
    if (found != g_bodies.dying.end()) {
        fall(*found, {});
        g_bodies.dying.erase(found);
    }
}

/** Moves the ragdoll of a dead character on to the corpse the guest copied it into. */
void follow_corpse(const corpses::Corpse &corpse) {
    const auto place = placement(corpse.prop);
    if (!place) {
        return;
    }
    fall_copied(corpse, place->origin);
    const auto body = std::find_if(g_bodies.list.begin(), g_bodies.list.end(), [&](const Body &b) {
        return copied_to(b, corpse, place->origin);
    });
    if (body == g_bodies.list.end()) {
        return;
    }
    body->former_character = std::exchange(body->character, 0);
    body->former_prop = std::exchange(body->prop, corpse.prop);
    body->former_object = std::exchange(body->object, corpse.object);
}

/** Hears that the guest rebuilt the matrices of a corpse. A new one is held back from its fade
 *  unless the console's timing is kept, and takes the ragdoll of the character it copies. */
void on_corpse(uint32_t object, uint32_t prop) {
    const bool known = std::any_of(
        g_bodies.corpses.begin(), g_bodies.corpses.end(), [&](const corpses::Corpse &c) {
            return c.object == object && c.prop == prop && corpses::stands(c);
        });
    if (!known) {
        auto corpse = corpses::read(object, prop);
        if (!corpse) {
            return;
        }
        std::erase_if(g_bodies.corpses, [&](const corpses::Corpse &c) { return c.prop == prop; });
        corpse->held = g_bodies.fade != 0 && corpses::take(*corpse);
        g_bodies.corpses.push_back(*corpse);
        follow_corpse(*corpse);
    }
    const auto body = std::find_if(g_bodies.list.begin(), g_bodies.list.end(), [&](const Body &b) {
        return b.character == 0 && b.object == object;
    });
    if (body != g_bodies.list.end()) {
        blend_over(*body);
    }
}

/** Ages the corpses and hands those whose time has come to the guest to fade. */
void age_corpses() {
    std::erase_if(g_bodies.corpses, [](const corpses::Corpse &c) { return !corpses::stands(c); });
    auto held = static_cast<size_t>(std::count_if(g_bodies.corpses.begin(), g_bodies.corpses.end(),
                                                  [](const corpses::Corpse &c) { return c.held; }));
    const double lifetime = double(g_bodies.fade) * motech_tick_rate_hz(g_bodies.rate);
    for (corpses::Corpse &corpse : g_bodies.corpses) {
        ++corpse.age;
        const bool due = g_bodies.fade != kNeverFade && double(corpse.age) >= lifetime;
        // The oldest ones come first, so they make room.
        const bool crowded = due || held > kMaxHeldCorpses;
        if (corpse.held && crowded && corpses::give_back(corpse)) {
            corpse.held = false;
            --held;
        }
    }
}

/** Tells whether a blend still wants its ragdoll this tick. */
bool is_active(const Body &body) {
    const int status = motech_character_blend_active(&body.blend, &kBlend);
    require(status, kNoBlend);
    return status > 0;
}

/** Tells whether a ragdoll lost what it moves: the character lives again, the level took its parts
 *  away, or the corpse was faded out and deleted. A living character keeps its ragdoll as long as
 *  its flinch lasts. */
bool ended(Body &body) {
    if (body.character == 0) {
        ++body.since;
        if (!shows_former(body)) {
            body.former_character = body.former_prop = body.former_object = 0;
        }
        return !corpses::stands({body.prop, body.object, body.model});
    }
    const auto state = peek<uint32_t>(body.character + kCharacterState);
    const auto prop = peek<uint32_t>(body.character + kCharacterProp);
    const auto object = prop ? peek<uint32_t>(*prop + kPropObject) : std::nullopt;
    const auto model = object ? peek<uint32_t>(*object + kObjectModel) : std::nullopt;
    const bool other_body = prop != body.prop || object != body.object || model != body.model;
    if (!state || other_body) {
        return true;
    }
    ++body.since;
    if (body.blend.phase == MOTECH_CHARACTER_ALIVE) {
        return !is_active(body);
    }
    body.dead = body.dead || *state == kDeadState;
    ++body.age;
    return body.dead ? *state != kDeadState : body.age > kDyingTicks;
}

/** Drives a ragdoll towards its animation, as strongly as its blend says. */
void drive(const Body &body) {
    const MoTechCharacterRig rig = rig_of(body);
    const MoTechCharacterFrame frame = frame_of(body, rig);
    const MoTechCharacterWorld world{&plugin(), g_bodies.world};
    require(motech_character_blend_apply(&frame, &world, body.ragdoll), "Cannot drive a ragdoll");
}

/** Tells whether a dead ragdoll has done its death and only lies there. */
bool lies(const Body &body) {
    return body.blend.phase == MOTECH_CHARACTER_DEAD && !is_active(body);
}

/** Puts a cluster to sleep, unless a bone of it still moves. */
void sleep(const std::vector<const Body *> &cluster) {
    bool awake = false;
    for (const Body *body : cluster) {
        for (size_t i = 0; i < body->bones.size(); ++i) {
            const MoTechBodyState state = state_of(bone_of(*body, i));
            if (motech_vec3_length(state.velocity) > kSettleSpeed) {
                return;
            }
            awake = awake || state.resting == 0;
        }
    }
    for (size_t i = 0; awake && i < cluster.size(); ++i) {
        rest(*cluster[i], true);
    }
}

/** Names the cluster of each ragdoll. Two whose roots may touch share a name. */
std::vector<size_t> clusters(const std::vector<MoTechVec3> &roots) {
    std::vector<size_t> names(roots.size());
    std::iota(names.begin(), names.end(), size_t{0});
    for (size_t i = 0; i < roots.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            if (may_touch(roots[i], roots[j])) {
                std::replace(names.begin(), names.end(), size_t{names[j]}, size_t{names[i]});
            }
        }
    }
    return names;
}

/** Puts one cluster to sleep once each of its ragdolls has lain long enough. */
void settle_cluster(const std::vector<size_t> &names, size_t name) {
    std::vector<const Body *> cluster;
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] != name) {
            continue;
        }
        if (g_bodies.list[i].lain < g_bodies.settle) {
            return;
        }
        cluster.push_back(&g_bodies.list[i]);
    }
    sleep(cluster);
}

/** Puts to sleep each cluster of near ragdolls that have all lain long enough. The engine sleeps a
 * heap only as a whole and only when all of its bones are still together, which among hundreds of
 * bones one twitch or another never lets happen. */
void settle() {
    bool due = false;
    for (Body &body : g_bodies.list) {
        body.lain = lies(body) ? body.lain + 1 : 0;
        const bool asks = body.lain >= g_bodies.settle && body.lain % g_bodies.again == 0;
        due = due || asks;
    }
    if (!due) {
        return;
    }
    std::vector<MoTechVec3> roots;
    for (const Body &body : g_bodies.list) {
        roots.push_back(limbs_of(body)[0].position);
    }
    const std::vector<size_t> names = clusters(roots);
    for (size_t name = 0; name < names.size(); ++name) {
        settle_cluster(names, name);
    }
}

/** Moves one pose. */
void walk_pose(guest::StateIo &io, MoTechPose &pose) {
    guest::fields(io, pose.position.x, pose.position.y, pose.position.z, pose.rotation.x,
                  pose.rotation.y, pose.rotation.z, pose.rotation.w);
}

/** Moves the saved state of the physics world. */
void walk_world(guest::StateIo &io) {
    static std::vector<uint8_t> bytes(kWorldStateBytes);
    size_t size = 0;
    if (!io.loading()) {
        require(plugin().state_save(g_bodies.world, bytes.data(), bytes.size(), &size),
                "Cannot save the bodies");
    }
    auto held = static_cast<uint32_t>(size);
    io.value(held);
    if (held > bytes.size()) {
        io.fail();
        return;
    }
    io.block(std::span(bytes).first(held));
    if (io.loading() && io.ok()) {
        require(plugin().state_restore(g_bodies.world, bytes.data(), held),
                "Cannot load the bodies");
    }
}

/** Moves one explosion. */
void walk_blast(guest::StateIo &io, Blast &b) {
    guest::fields(io, b.particle, b.quiet, b.centre.x, b.centre.y, b.centre.z, b.radius);
}

/** Moves one death that follows its clip. */
void walk_dying(guest::StateIo &io, Dying &d) {
    guest::fields(io, d.character, d.prop, d.object, d.model, d.ticks, d.dead, d.shot.seen,
                  d.shot.from.x, d.shot.from.y, d.shot.from.z, d.shot.weapon, d.struck, d.part,
                  d.blasted);
    walk_blast(io, d.blast);
}

/** Moves one ragdoll and its blend. */
void walk_body(guest::StateIo &io, Body &b) {
    guest::fields(io, b.character, b.prop, b.object, b.model, b.age, b.dead, b.ragdoll, b.struck,
                  b.part, b.since, b.lain, b.blend.enabled, b.blend.phase, b.blend.dead_ticks,
                  b.blend.struck, b.former_character, b.former_prop, b.former_object);
    for (uint32_t &left : b.blend.flinch) {
        io.value(left);
    }
    guest::walk_list(io, b.bones, walk_pose);
    guest::walk_list(io, b.animation, walk_pose);
    guest::walk_list(io, b.parents, [](guest::StateIo &at, int32_t &v) { at.value(v); });
    guest::walk_list(io, b.masses, [](guest::StateIo &at, float &v) { at.value(v); });
}
} // namespace

const MoTechPhysicsApi &plugin() {
    static MoTechJolt *const jolt = [] {
        MoTechJolt *made = nullptr;
        require(motech_jolt_create(&made), "Cannot start the physics");
        return made;
    }();
    return *motech_jolt_api(jolt);
}

const MoTechDeathProfile &death_marks() {
    return kDeathMarks;
}

uint32_t collision_steps(MoTechTickRate rate) {
    // The fewest steps of a tick that are no longer than an NTSC field. A longer one lets bones
    // pass a floor, and each one more costs a heap of ragdolls its share of the tick again.
    const uint64_t length = rate.period_ns * sys::kNtscRate.ticks;
    const uint64_t unit = rate.ticks * sys::kNtscRate.period_ns;
    return static_cast<uint32_t>((length + unit - 1) / unit);
}

void open(MoTechTickRate rate) {
    stop();
    require(motech_death_profile_check(&kDeathMarks), "Cannot use the release marks");
    MoTechPhysicsConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechPhysicsConfig);
    config.tick_rate = rate;
    config.gravity = {0, kGravity, 0};
    config.max_bodies = kWorldBodies;
    config.max_ragdolls = kMaxBodies;
    config.threads = std::clamp(std::thread::hardware_concurrency(), 1u, kMostThreads);
    config.max_speed = kMaxSpeed;
    config.max_spin = kMaxSpin;
    config.max_kick = kMaxKick;
    config.rest_speed = kRestSpeed;
    config.rest_seconds = kRestSeconds;
    config.state_bytes = kWorldStateBytes;
    config.collision_steps = collision_steps(rate);
    require(plugin().world_create(plugin().self, &config, &g_bodies.world),
            "Cannot open the world");
    g_bodies.rate = rate;
    require(motech_physics_seconds_to_ticks(rate, static_cast<double>(kSettleSeconds),
                                            &g_bodies.settle),
            "Cannot time the rest of the dead");
    require(
        motech_physics_seconds_to_ticks(rate, static_cast<double>(kSettleAgain), &g_bodies.again),
        "Cannot time the rest of the dead");
}

void start(MoTechTickRate rate) {
    open(rate);
    game_set_body_hooks({on_kill, on_pose, on_moved, on_hit, on_blast, on_corpse});
    g_bodies.listening = true;
}

bool listening() {
    return g_bodies.listening;
}

void retire() {
    for (const corpses::Corpse &corpse : g_bodies.corpses) {
        if (corpse.held && corpses::stands(corpse)) {
            (void)corpses::give_back(corpse); // a full guest keeps the corpse lying
        }
    }
    stop();
}

std::optional<MoTechCharacterWorld> ground() {
    if (!g_bodies.world) {
        return {};
    }
    if (!g_bodies.looked) {
        g_bodies.looked = true;
        (void)stand_level();
    }
    if (g_bodies.ground == 0) {
        return {};
    }
    return MoTechCharacterWorld{&plugin(), g_bodies.world};
}

void stop() {
    game_set_body_hooks({});
    if (g_bodies.world) {
        plugin().world_destroy(g_bodies.world);
    }
    g_bodies = {};
}

void keep_corpses(int seconds) {
    g_bodies.fade = seconds;
}

void step() {
    if (!g_bodies.world) {
        return;
    }
    for (size_t i = g_bodies.list.size(); i-- > 0;) {
        if (ended(g_bodies.list[i])) {
            remove(i);
        }
    }
    age_corpses();
    std::erase_if(g_bodies.tracks, [](Track &t) {
        ++t.idle;
        return ++t.quiet > kPoseTicks;
    });
    std::erase_if(g_bodies.blasts, [](Blast &b) { return ++b.quiet > 1; });
    g_bodies.looked = false;
    follow_clips(); // after the poses aged, so a ragdoll starts from the ones of this tick
    for (const Body &body : g_bodies.list) {
        drive(body);
    }
    settle();
    require(plugin().step(g_bodies.world), "Cannot step the bodies");
    for (Body &body : g_bodies.list) {
        require(motech_character_blend_step(&body.blend, &kBlend), kNoBlend);
    }
}

size_t count() {
    return g_bodies.list.size();
}

size_t asleep() {
    return static_cast<size_t>(
        std::count_if(g_bodies.list.begin(), g_bodies.list.end(),
                      [](const Body &b) { return state_of(bone_of(b, 0)).resting == 1; }));
}

bool moves(uint32_t object) {
    const bool follows = std::any_of(g_bodies.dying.begin(), g_bodies.dying.end(),
                                     [&](const Dying &d) { return d.object == object; });
    return follows || std::any_of(g_bodies.list.begin(), g_bodies.list.end(), [&](const Body &b) {
               if (b.blend.phase != MOTECH_CHARACTER_DEAD) {
                   return false;
               }
               if (b.object == object) {
                   return true;
               }
               return b.former_object == object && shows_former(b);
           });
}

void walk(guest::StateIo &io) {
    bool open = g_bodies.world != nullptr;
    io.value(open);
    if (open != (g_bodies.world != nullptr)) {
        io.fail(); // a match gives every machine the same setting
        return;
    }
    if (!open) {
        return;
    }
    walk_world(io);
    guest::fields(io, g_bodies.ground, g_bodies.standing);
    guest::walk_list(io, g_bodies.tracks, [](guest::StateIo &at, Track &t) {
        guest::fields(at, t.object, t.model, t.idle, t.quiet, t.was.x, t.was.y, t.was.z, t.at.x,
                      t.at.y, t.at.z);
        guest::walk_list(at, t.before, walk_pose);
        guest::walk_list(at, t.now, walk_pose);
    });
    guest::walk_list(io, g_bodies.list, walk_body);
    guest::walk_list(io, g_bodies.dying, walk_dying);
    guest::walk_list(io, g_bodies.blasts, walk_blast);
    guest::walk_list(io, g_bodies.corpses, [](guest::StateIo &at, corpses::Corpse &c) {
        guest::fields(at, c.prop, c.object, c.model, c.age, c.held);
    });
    if (io.loading()) {
        g_bodies.looked = false;
    }
}
} // namespace dfs::bodies

void walk_bodies(dfs::guest::StateIo &io) {
    dfs::bodies::walk(io);
}
