// SPDX-License-Identifier: GPL-3.0-or-later
// Ragdolls over the characters of the guest. The guest keeps a tree of parts in front of each model
// and one 4 by 4 matrix per part, for row vectors, in the space of the character. Only plain
// arithmetic and square roots are used here, so every machine of a match gets the same bits.
#include "boot/game_bodies.h"
#include "boot/game_figure.h"
#include "boot/game_level.h"
#include "ee/guest.h"
#include "ee/guest_parts.h"
#include "g_public.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <motech_jolt.h>
}

namespace dfs::bodies {
using namespace dfs::figure;
namespace {
// ---- where the guest keeps a character, the same in all three editions
/** From a character: its state, its prop, and the state that a dead one has. */
constexpr uint32_t kCharacterState = 0xa9c, kCharacterProp = 3020;
constexpr uint32_t kDeadState = 16;
/** From a prop: its object. */
constexpr uint32_t kPropObject = 32;

// ---- how a limb is shaped, in meters, kilograms and radians
constexpr float kThinnest = 0.04f, kThickest = 0.14f, kThickness = 0.25f;
constexpr float kShortest = 0.05f, kLeafShare = 0.5f, kLoneLimb = 0.2f, kStraightest = 0.01f;
/** Half the straight part of the shortest capsule, which is the least the engine takes of a bone.
 */
constexpr float kLeastHalf = 0.02f;
constexpr float kDensity = 1000.0f, kLightest = 0.5f, kHeaviest = 25.0f;
constexpr float kPi = 3.14159265358979f, kHalf = 0.5f;
constexpr float kSwing = 0.7f, kTwist = 0.35f, kJointFriction = 2.0f;
constexpr float kFriction = 0.8f, kBounce = 0.05f, kDamping = 0.1f, kSpinDamping = 0.3f;
// ---- the world
constexpr float kGravity = -9.81f, kMaxSpeed = 32.0f, kMaxSpin = 20.0f, kMaxKick = 5.0f;
constexpr float kRestSpeed = 0.05f, kRestSeconds = 0.5f;
/** Every bone of every ragdoll and the one body of the level. */
constexpr uint32_t kWorldBodies = static_cast<uint32_t>(kMaxBodies * kMaxBones + 1);
constexpr size_t kWorldStateBytes = size_t{1} << guest::kMebibyteShift;
/** The guest thread steps the few ragdolls alone. More threads give equal bits and more waiting. */
constexpr uint32_t kWorldThreads = 1;
/** The collision bits of the level and of the limbs. A limb touches the level and the limbs of
 * other ragdolls. The engine keeps the bones of one ragdoll apart. */
constexpr uint16_t kWorldGroup = 1u << 0, kLimbGroup = 1u << 1;
/** The farthest a body and an anchor may lie, on one axis, for the engine to hold them. */
constexpr float kPlaceMost = 1.0e7f, kAnchorMost = 1.0e6f;
/** Ticks a kill has to turn its character dead, and ticks an unseen pose is kept. */
constexpr uint32_t kDyingTicks = 60, kPoseTicks = 120;
/** Ticks a pose stays where its character is. The guest gives no pose while a bot is not shown, and
 *  an older pose would start a ragdoll where the character no longer stands. */
constexpr uint32_t kFreshTicks = 6;

/** Places a pose that is given inside another one. */
MoTechPose within(const MoTechPose &outer, const MoTechPose &inner) {
    return {motech_vec3_add(outer.position, motech_quat_rotate(outer.rotation, inner.position)),
            motech_quat_normalize(motech_quat_mul(outer.rotation, inner.rotation))};
}
/** Gives a pose as another one sees it. */
MoTechPose seen_from(const MoTechPose &outer, const MoTechPose &pose) {
    const MoTechQuat back = motech_quat_inverse(outer.rotation);
    return {motech_quat_rotate(back, motech_vec3_sub(pose.position, outer.position)),
            motech_quat_normalize(motech_quat_mul(back, pose.rotation))};
}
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
    std::vector<MoTechPose> bones; // each bone as its limb sees it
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
    std::vector<Track> tracks;
    std::vector<Body> list;
    std::vector<Level> levels;
    MoTechBodyId ground = 0; // the body of the level that stands, zero before the first kill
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
    if (!(limb.length > 0 && limb.length <= kAnchorMost) || !within_reach(from, kPlaceMost)) {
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

/** Shapes every bone from its origin towards its farthest child. A bone without a child goes on in
 *  the direction it came from, as far as the level lets it. */
std::vector<Limb> shape_limbs(const Skeleton &skeleton, const std::vector<MoTechPose> &poses) {
    std::vector<Limb> limbs(poses.size(), Limb{motech_vec3(0, 1, 0), 0, {}});
    reach_children(skeleton, poses, limbs);
    for (size_t i = 0; i < limbs.size(); ++i) {
        Limb &limb = limbs[i];
        const int parent = skeleton.bones[i].parent;
        if (limb.length == 0) {
            if (parent >= 0) {
                const Limb &from = limbs[static_cast<size_t>(parent)];
                limb.direction = from.direction;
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

/** Joins every limb to its parent at the origin of its bone. */
std::vector<MoTechRagdollJoint> join(const Skeleton &skeleton, const std::vector<Limb> &limbs,
                                     const std::vector<MoTechPose> &poses,
                                     const std::vector<std::string> &names) {
    std::vector<MoTechRagdollJoint> joints(limbs.size());
    for (size_t i = 0; i < limbs.size(); ++i) {
        MoTechRagdollJoint &joint = joints[i];
        joint.bone = names[i].c_str();
        joint.parent = skeleton.bones[i].parent;
        joint.kind = MOTECH_JOINT_BALL;
        joint.body = describe(limbs[i]);
        joint.swing = kSwing;
        joint.twist_min = -kTwist;
        joint.twist_max = kTwist;
        joint.friction_torque = kJointFriction;
        // The twist axis is x, so x lies along the limb.
        const Affine frame = matrix_of({{0, 0, 0}, limbs[i].body.rotation});
        const MoTechPose anchor{poses[i].position, rotation_of(frame.y, frame.z, frame.x)};
        joint.child_frame = seen_from(limbs[i].body, anchor);
        joint.parent_frame = joint.parent >= 0
                                 ? seen_from(limbs[static_cast<size_t>(joint.parent)].body, anchor)
                                 : joint.child_frame;
    }
    return joints;
}

/** Takes a ragdoll out of the world. */
void remove(size_t index) {
    require(plugin().ragdoll_destroy(g_bodies.world, g_bodies.list[index].ragdoll),
            "Cannot remove a ragdoll");
    g_bodies.list.erase(g_bodies.list.begin() + static_cast<std::ptrdiff_t>(index));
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
    if (i > 0 && (!within_reach(joints[i].parent_frame.position, kAnchorMost) ||
                  !within_reach(joints[i].child_frame.position, kAnchorMost))) {
        return "anchors_fit";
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

/** Creates the ragdoll of a character from its last two poses. A character whose shape the physics
 *  refuses dies the way the guest shows. */
void raise(Body body, const Track &track, const Skeleton &skeleton) {
    if (!stand_level()) {
        return;
    }
    const std::vector<Limb> limbs = shape_limbs(skeleton, track.now);
    std::vector<std::string> names;
    std::vector<MoTechPose> before, now;
    for (size_t i = 0; i < limbs.size(); ++i) {
        names.push_back("bone" + std::to_string(i));
        const MoTechPose bone = seen_from(limbs[i].body, track.now[i]);
        body.bones.push_back(bone);
        now.push_back(limbs[i].body);
        before.push_back(within(track.before[i], seen_from(track.now[i], limbs[i].body)));
    }
    auto joints = join(skeleton, limbs, track.now, names);
    const MoTechRagdollEntry entry{before.data(), now.data(), now.size(), g_bodies.rate, kMaxSpin};
    int status = motech_ragdoll_enter(&entry, joints.data(), joints.size());
    if (status == MOTECH_OK) {
        // Only a ragdoll that can start may take the place of the oldest one.
        if (g_bodies.list.size() >= kMaxBodies) {
            remove(0);
        }
        const MoTechRagdollDesc desc{joints.data(), joints.size()};
        status = plugin().ragdoll_create(g_bodies.world, &desc, &body.ragdoll);
    }
    if (status == MOTECH_ERR_INVALID) {
        report_refusal(joints, limbs, entry);
        return;
    }
    require(status, "Cannot create a ragdoll");
    g_bodies.list.push_back(std::move(body));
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
    if (!read(track.now, 0, place) || !read(track.before, -1, prior) || track.now.empty() ||
        track.before.size() != track.now.size()) {
        return {};
    }
    return track;
}

/** Hears of a kill. A character without a fresh pose, as a bot that no viewport shows, is posed
 *  now. One that cannot be posed dies the way the guest shows. */
void on_kill(uint32_t, uint32_t victim, const GamePose &pose) {
    const auto prop = peek<uint32_t>(victim + kCharacterProp);
    if (!prop) {
        return;
    }
    const auto object = peek<uint32_t>(*prop + kPropObject);
    if (!object) {
        return;
    }
    const auto place = placement(*prop);
    const bool moving = std::any_of(g_bodies.list.begin(), g_bodies.list.end(),
                                    [&](const Body &b) { return b.character == victim; });
    if (!place || moving) {
        return;
    }
    const Track *track = track_of(*object);
    std::optional<Track> made;
    if (!track || track->idle > kFreshTicks) {
        made = posed_now(*object, *place, track, pose);
        track = made ? &*made : nullptr;
    }
    if (!track) {
        return;
    }
    const auto skeleton = read_skeleton(track->model);
    if (!skeleton || skeleton->bones.size() != track->now.size()) {
        return;
    }
    Body body;
    body.character = victim;
    body.prop = *prop;
    body.object = *object;
    body.model = track->model;
    raise(std::move(body), *track, *skeleton);
}

/** Notes the pose of a living character. */
void follow(uint32_t object, uint32_t prop) {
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
    if (const auto place = placement(prop)) {
        note_place(track_for(object), place->origin);
    }
}

/** Writes the pose of a ragdoll over the pose the guest just made. */
void lay(const Body &body) {
    const auto place = placement(body.prop);
    const auto back = place ? inverse(*place) : std::nullopt;
    const auto skeleton = read_skeleton(body.model);
    if (!back || !skeleton || skeleton->bones.size() != body.bones.size()) {
        return;
    }
    std::vector<MoTechPose> limbs(body.bones.size());
    require(plugin().ragdoll_pose(g_bodies.world, body.ragdoll, limbs.data(), limbs.size()),
            "Cannot read a ragdoll");
    std::vector<std::optional<Affine>> places;
    for (size_t i = 0; i < limbs.size(); ++i) {
        places.emplace_back(then(matrix_of(within(limbs[i], body.bones[i])), *back));
    }
    move_bones(body.object, *skeleton, places);
}

/** Hears that the guest rebuilt the matrices of a character. */
void on_pose(uint32_t object, uint32_t prop) {
    const auto body = std::find_if(g_bodies.list.begin(), g_bodies.list.end(),
                                   [&](const Body &b) { return b.object == object; });
    if (body != g_bodies.list.end()) {
        lay(*body);
    } else {
        follow(object, prop);
    }
}

/** Tells whether a ragdoll lost its character: it lives again, or the level took its parts away. */
bool ended(Body &body) {
    const auto state = peek<uint32_t>(body.character + kCharacterState);
    const auto prop = peek<uint32_t>(body.character + kCharacterProp);
    const auto object = prop ? peek<uint32_t>(*prop + kPropObject) : std::nullopt;
    const auto model = object ? peek<uint32_t>(*object + kObjectModel) : std::nullopt;
    if (!state || prop != body.prop || object != body.object || model != body.model) {
        return true;
    }
    body.dead = body.dead || *state == kDeadState;
    ++body.age;
    return body.dead ? *state != kDeadState : body.age > kDyingTicks;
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
} // namespace

const MoTechPhysicsApi &plugin() {
    static MoTechJolt *const jolt = [] {
        MoTechJolt *made = nullptr;
        require(motech_jolt_create(&made), "Cannot start the physics");
        return made;
    }();
    return *motech_jolt_api(jolt);
}

void start(MoTechTickRate rate) {
    stop();
    MoTechPhysicsConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechPhysicsConfig);
    config.tick_rate = rate;
    config.gravity = {0, kGravity, 0};
    config.max_bodies = kWorldBodies;
    config.max_ragdolls = kMaxBodies;
    config.threads = kWorldThreads;
    config.max_speed = kMaxSpeed;
    config.max_spin = kMaxSpin;
    config.max_kick = kMaxKick;
    config.rest_speed = kRestSpeed;
    config.rest_seconds = kRestSeconds;
    config.state_bytes = kWorldStateBytes;
    require(plugin().world_create(plugin().self, &config, &g_bodies.world),
            "Cannot open the world");
    g_bodies.rate = rate;
    game_set_body_hooks({on_kill, on_pose, on_moved});
}

void stop() {
    game_set_body_hooks({});
    if (g_bodies.world) {
        plugin().world_destroy(g_bodies.world);
    }
    g_bodies = {};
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
    std::erase_if(g_bodies.tracks, [](Track &t) {
        ++t.idle;
        return ++t.quiet > kPoseTicks;
    });
    require(plugin().step(g_bodies.world), "Cannot step the bodies");
}

size_t count() {
    return g_bodies.list.size();
}

bool moves(uint32_t object) {
    return std::any_of(g_bodies.list.begin(), g_bodies.list.end(),
                       [&](const Body &b) { return b.object == object; });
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
    guest::walk_list(io, g_bodies.list, [](guest::StateIo &at, Body &b) {
        guest::fields(at, b.character, b.prop, b.object, b.model, b.age, b.dead, b.ragdoll);
        guest::walk_list(at, b.bones, walk_pose);
    });
}
} // namespace dfs::bodies

void walk_bodies(dfs::guest::StateIo &io) {
    dfs::bodies::walk(io);
}
