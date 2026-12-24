// SPDX-License-Identifier: GPL-3.0-or-later
// Ragdolls over the characters of the guest. The guest keeps a tree of parts in front of each model
// and one 4 by 4 matrix per part, for row vectors, in the space of the character. Only plain
// arithmetic and square roots are used here, so every machine of a match gets the same bits.
#include "boot/game_bodies.h"
#include "ee/guest.h"
#include "ee/guest_parts.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <motech_jolt.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace dfs::bodies {
namespace {
// ---- where the guest keeps a character, the same in all three editions
/** From a character: its state, its prop, and the state that a dead one has. */
constexpr uint32_t kCharacterState = 0xa9c, kCharacterProp = 3020;
constexpr uint32_t kDeadState = 16;
/** From a prop: its object, its position and its turn in degrees. */
constexpr uint32_t kPropObject = 32, kPropPosition = 48, kPropTurn = 80;
/** From an object: its model and its matrices. */
constexpr uint32_t kObjectModel = 0, kObjectMatrices = 4;
/** One part: its bytes, and where its matrix, its first child and its next sibling stand. */
constexpr uint32_t kPartBytes = 80, kPartMatrix = 1, kPartChild = 3, kPartNext = 4;
/** The type of a part that is a bone, and of one whose children belong to another tree. */
constexpr int kBonePart = 0, kClosedPart = 3;
constexpr uint32_t kMatrixBytes = 64, kMatrixRow = 4;
constexpr size_t kMatrixFloats = 16, kOriginRow = 3;
constexpr int kMaxParts = 127;
constexpr size_t kMaxBones = MOTECH_RAGDOLL_MAX_JOINTS;

// ---- how a limb is shaped, in meters, kilograms and radians
constexpr float kThinnest = 0.04f, kThickest = 0.14f, kThickness = 0.25f;
constexpr float kShortest = 0.05f, kLeafShare = 0.5f, kLoneLimb = 0.2f, kStraightest = 0.01f;
constexpr float kDensity = 1000.0f, kLightest = 0.5f, kHeaviest = 25.0f;
constexpr float kPi = 3.14159265358979f, kHalf = 0.5f;
constexpr float kSwing = 0.7f, kTwist = 0.35f, kJointFriction = 2.0f;
constexpr float kFriction = 0.8f, kBounce = 0.05f, kDamping = 0.1f, kSpinDamping = 0.3f;
constexpr float kGroundReach = 25.0f, kGroundDepth = 0.5f;
// ---- the world
constexpr float kGravity = -9.81f, kMaxSpeed = 32.0f, kMaxSpin = 20.0f, kMaxKick = 5.0f;
constexpr float kRestSpeed = 0.05f, kRestSeconds = 0.5f;
constexpr uint32_t kWorldBodies = static_cast<uint32_t>(kMaxBodies * (kMaxBones + 1));
constexpr size_t kWorldStateBytes = size_t{1} << guest::kMebibyteShift;
/** The collision bit of every limb. The bits below it belong to one ragdoll and its ground each. */
constexpr uint16_t kLimbGroup = 1u << 15;
/** Ticks a kill has to turn its character dead, and ticks an unseen pose is kept. */
constexpr uint32_t kDyingTicks = 60, kPoseTicks = 120;

/** An affine matrix for row vectors: where the three axes and the origin go. */
struct Affine {
    MoTechVec3 x, y, z, origin;
};

/** Turns a direction by a matrix. */
MoTechVec3 turn(const Affine &m, MoTechVec3 v) {
    return motech_vec3_add(
        motech_vec3_add(motech_vec3_scale(m.x, v.x), motech_vec3_scale(m.y, v.y)),
        motech_vec3_scale(m.z, v.z));
}
/** Gives the matrix that applies the first one and then the second. */
Affine then(const Affine &a, const Affine &b) {
    return {turn(b, a.x), turn(b, a.y), turn(b, a.z), motech_vec3_add(turn(b, a.origin), b.origin)};
}
/** Inverts a matrix. Empty when it is flat. */
std::optional<Affine> inverse(const Affine &m) {
    const MoTechVec3 a = motech_vec3_cross(m.y, m.z), b = motech_vec3_cross(m.z, m.x),
                     c = motech_vec3_cross(m.x, m.y);
    const float volume = motech_vec3_dot(m.x, a);
    if (!std::isfinite(volume) || volume == 0.0f) {
        return {};
    }
    const float s = 1.0f / volume;
    Affine out{{a.x * s, b.x * s, c.x * s},
               {a.y * s, b.y * s, c.y * s},
               {a.z * s, b.z * s, c.z * s},
               {0, 0, 0}};
    out.origin = motech_vec3_scale(turn(out, m.origin), -1.0f);
    return out;
}
/** Gives the matrix of a pose. */
Affine matrix_of(const MoTechPose &pose) {
    return {motech_quat_rotate(pose.rotation, motech_vec3(1, 0, 0)),
            motech_quat_rotate(pose.rotation, motech_vec3(0, 1, 0)),
            motech_quat_rotate(pose.rotation, motech_vec3(0, 0, 1)), pose.position};
}
/** Gives the rotation of three axes that stand at right angles and have length one. */
MoTechQuat rotation_of(MoTechVec3 x, MoTechVec3 y, MoTechVec3 z) {
    const float trace = x.x + y.y + z.z;
    MoTechQuat q;
    if (trace > 0) {
        q = motech_quat(y.z - z.y, z.x - x.z, x.y - y.x, trace + 1.0f);
    } else if (x.x >= y.y && x.x >= z.z) {
        q = motech_quat(1.0f + x.x - y.y - z.z, x.y + y.x, z.x + x.z, y.z - z.y);
    } else if (y.y >= z.z) {
        q = motech_quat(x.y + y.x, 1.0f + y.y - x.x - z.z, y.z + z.y, z.x - x.z);
    } else {
        q = motech_quat(z.x + x.z, y.z + z.y, 1.0f + z.z - x.x - y.y, x.y - y.x);
    }
    return motech_quat_normalize(q);
}
/** Gives the pose of a matrix, without its scale. */
MoTechPose pose_of(const Affine &m) {
    const MoTechVec3 x = motech_vec3_normalize(m.x);
    const MoTechVec3 z = motech_vec3_normalize(motech_vec3_cross(x, m.y));
    return {m.origin, rotation_of(x, motech_vec3_cross(z, x), z)};
}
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

/** The sine and the cosine of an angle in degrees, by their series. The library functions may
 * differ between two machines of a match. */
std::pair<float, float> sine_cosine(float degrees) {
    constexpr double turn_degrees = 360.0, half_turn = 180.0;
    constexpr double half_turn_radians = 3.14159265358979323846;
    constexpr int terms = 12;
    const auto whole = static_cast<double>(degrees);
    const double reduced = whole - turn_degrees * std::floor((whole + half_turn) / turn_degrees);
    const double angle = reduced * half_turn_radians / half_turn;
    double sine = 0, cosine = 0, term = 1;
    for (int n = 0; n < 2 * terms; ++n) {
        // The four phases of the series: +cos, +sin, -cos, -sin.
        const double signed_term = (n / 2) % 2 == 0 ? term : -term;
        (n % 2 == 0 ? cosine : sine) += signed_term;
        term *= angle / (n + 1);
    }
    return {static_cast<float>(sine), static_cast<float>(cosine)};
}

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
/** The skeleton of a model: its bones, parents first, and the bone each matrix follows. */
struct Skeleton {
    std::vector<Bone> bones;
    std::vector<std::pair<int, int>> matrices; // a matrix and the bone it moves with
};

/** Where a walk over the parts stands. */
struct Visit {
    int part, bone;
};

/** One part of a model as the guest keeps it. */
struct Part {
    int type, matrix, child, next;
};
/** Reads a byte of the guest as the signed number it stands for. */
int signed_byte(uint8_t byte) {
    constexpr int values = 256;
    return byte < values / 2 ? int{byte} : int{byte} - values;
}
/** Reads a part. Empty when it lies outside guest memory. */
std::optional<Part> read_part(uint32_t first, int index) {
    const auto bytes =
        peek<std::array<uint8_t, kPartNext + 1>>(first + static_cast<uint32_t>(index) * kPartBytes);
    if (!bytes) {
        return {};
    }
    return Part{signed_byte((*bytes)[0]), signed_byte((*bytes)[kPartMatrix]),
                signed_byte((*bytes)[kPartChild]), signed_byte((*bytes)[kPartNext])};
}

/** Adds a part to a skeleton and gives the bone that its children hang on. A second tree beside the
 *  first bone hangs on that one, since a ragdoll has a single root. */
int add_part(Skeleton &out, const Part &part, int bone) {
    if (part.matrix < 0) {
        return bone;
    }
    if (part.type == kBonePart) {
        out.bones.push_back({part.matrix, out.bones.empty() ? -1 : std::max(bone, 0)});
        bone = static_cast<int>(out.bones.size()) - 1;
    }
    out.matrices.emplace_back(part.matrix, std::max(bone, 0));
    return bone;
}

/** Reads the skeleton of a model in the order the guest walks its parts. Empty when the tree is not
 *  one, or has no bone. */
std::optional<Skeleton> read_skeleton(uint32_t model) {
    const auto parts = peek<int32_t>(model);
    if (!parts || *parts < 1 || *parts > kMaxParts) {
        return {};
    }
    const uint32_t first = model - static_cast<uint32_t>(*parts) * kPartBytes;
    Skeleton out;
    std::vector<Visit> open{{0, -1}};
    for (int seen = 0; !open.empty(); ++seen) {
        const Visit at = open.back();
        open.pop_back();
        // A tree visits each part once, so more visits than parts mean a circle.
        const auto part =
            seen < *parts && at.part < *parts ? read_part(first, at.part) : std::nullopt;
        if (!part) {
            return {};
        }
        const int bone = add_part(out, *part, at.bone);
        if (part->next >= 0) {
            open.push_back({part->next, at.bone});
        }
        if (part->child >= 0 && part->type != kClosedPart) {
            open.push_back({part->child, bone});
        }
    }
    if (out.bones.empty() || out.bones.size() > kMaxBones) {
        return {};
    }
    return out;
}

/** The guest address of one matrix of an object. */
std::optional<uint32_t> matrix_address(uint32_t object, int index) {
    const auto matrices = peek<uint32_t>(object + kObjectMatrices);
    if (!matrices || *matrices == 0) {
        return {};
    }
    return *matrices + static_cast<uint32_t>(index) * kMatrixBytes;
}
/** Reads one matrix of an object. */
std::optional<Affine> read_matrix(uint32_t object, int index) {
    const auto address = matrix_address(object, index);
    const auto m = address ? peek<std::array<float, kMatrixFloats>>(*address) : std::nullopt;
    if (!m || !std::all_of(m->begin(), m->end(), [](float f) { return std::isfinite(f); })) {
        return {};
    }
    const auto row = [&](size_t r) {
        return motech_vec3((*m)[r * kMatrixRow], (*m)[r * kMatrixRow + 1],
                           (*m)[r * kMatrixRow + 2]);
    };
    return Affine{row(0), row(1), row(2), row(kOriginRow)};
}
/** Writes one matrix of an object. The fourth column stays as the guest left it. */
void write_matrix(uint32_t object, int index, const Affine &m) {
    const auto address = matrix_address(object, index);
    if (!address || !peek<std::array<float, kMatrixFloats>>(*address)) {
        return;
    }
    const MoTechVec3 rows[] = {m.x, m.y, m.z, m.origin};
    for (uint32_t r = 0; r < std::size(rows); ++r) {
        std::memcpy(ram_ptr(*address + r * kMatrixRow * static_cast<uint32_t>(sizeof(float))),
                    &rows[r], sizeof rows[r]);
    }
}

/** Where a prop stands in the level. */
std::optional<Affine> placement(uint32_t prop) {
    const auto position = peek<MoTechVec3>(prop + kPropPosition);
    const auto degrees = peek<float>(prop + kPropTurn);
    if (!position || !degrees || !std::isfinite(*degrees)) {
        return {};
    }
    const auto [s, c] = sine_cosine(*degrees);
    return Affine{{c, 0, -s}, {0, 1, 0}, {s, 0, c}, *position};
}

/** The last two poses of a living character, which a ragdoll starts from. */
struct Track {
    uint32_t object = 0, model = 0, idle = 0;
    std::vector<MoTechPose> before, now;
};
/** One ragdoll and the character it moves. */
struct Body {
    uint32_t character = 0, prop = 0, object = 0, model = 0, age = 0, slot = 0;
    bool dead = false; // the guest has put the character into its dead state
    MoTechRagdollId ragdoll = 0;
    MoTechBodyId ground = 0;
    std::vector<MoTechPose> bones; // each bone as its limb sees it
};
/** Everything between two ticks. */
struct Bodies {
    MoTechPhysicsWorld *world = nullptr;
    MoTechTickRate rate{};
    std::vector<Track> tracks;
    std::vector<Body> list;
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

/** Shapes every bone from its origin towards its farthest child. A bone without a child goes on in
 *  the direction it came from. */
std::vector<Limb> shape_limbs(const Skeleton &skeleton, const std::vector<MoTechPose> &poses) {
    std::vector<Limb> limbs(poses.size(), Limb{motech_vec3(0, 1, 0), 0, {}});
    reach_children(skeleton, poses, limbs);
    for (size_t i = 0; i < limbs.size(); ++i) {
        Limb &limb = limbs[i];
        const int parent = skeleton.bones[i].parent;
        if (limb.length == 0 && parent >= 0) {
            const Limb &from = limbs[static_cast<size_t>(parent)];
            limb.direction = from.direction;
            limb.length = from.length * kLeafShare;
        }
        limb.length = std::max(limb.length > 0 ? limb.length : kLoneLimb, kShortest);
        const MoTechVec3 half = motech_vec3_scale(limb.direction, limb.length * kHalf);
        limb.body = {motech_vec3_add(poses[i].position, half), along(limb.direction)};
    }
    return limbs;
}

/** Describes the body of a limb that touches only the ground of its own ragdoll. */
MoTechBodyDesc describe(const Limb &limb, uint32_t slot) {
    const float radius = std::clamp(limb.length * kThickness, kThinnest, kThickest);
    MoTechBodyDesc desc{};
    desc.shape = MOTECH_SHAPE_CAPSULE;
    desc.motion = MOTECH_MOTION_FREE;
    desc.size = {radius, std::max(limb.length * kHalf - radius, kStraightest), 0};
    desc.position = limb.body.position;
    desc.rotation = limb.body.rotation;
    desc.mass = std::clamp(kDensity * kPi * radius * radius * limb.length, kLightest, kHeaviest);
    desc.friction = kFriction;
    desc.bounce = kBounce;
    desc.damping = kDamping;
    desc.spin_damping = kSpinDamping;
    desc.group = kLimbGroup;
    desc.mask = static_cast<uint16_t>(1u << slot);
    desc.fast = 1;
    return desc;
}

/** Joins every limb to its parent at the origin of its bone. */
std::vector<MoTechRagdollJoint> join(const Skeleton &skeleton, const std::vector<Limb> &limbs,
                                     const std::vector<MoTechPose> &poses,
                                     const std::vector<std::string> &names, uint32_t slot) {
    std::vector<MoTechRagdollJoint> joints(limbs.size());
    for (size_t i = 0; i < limbs.size(); ++i) {
        MoTechRagdollJoint &joint = joints[i];
        joint.bone = names[i].c_str();
        joint.parent = skeleton.bones[i].parent;
        joint.kind = MOTECH_JOINT_BALL;
        joint.body = describe(limbs[i], slot);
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

/** Lays the ground of a ragdoll at the height its character stands on. The level has no mesh here,
 *  so a body that leaves its floor goes on at the same height. */
MoTechBodyId lay_ground(const Affine &place, uint32_t slot) {
    MoTechBodyDesc desc{};
    desc.shape = MOTECH_SHAPE_BOX;
    desc.motion = MOTECH_MOTION_FIXED;
    desc.size = {kGroundReach, kGroundDepth, kGroundReach};
    desc.position = {place.origin.x, place.origin.y - kGroundDepth, place.origin.z};
    desc.rotation = motech_quat_identity();
    desc.friction = kFriction;
    desc.bounce = kBounce;
    desc.group = static_cast<uint16_t>(1u << slot);
    desc.mask = kLimbGroup;
    MoTechBodyId ground = 0;
    require(plugin().body_create(g_bodies.world, &desc, &ground), "Cannot lay the ground");
    return ground;
}

/** Takes a ragdoll out of the world. */
void remove(size_t index) {
    const Body &body = g_bodies.list[index];
    require(plugin().ragdoll_destroy(g_bodies.world, body.ragdoll), "Cannot remove a ragdoll");
    require(plugin().body_destroy(g_bodies.world, body.ground), "Cannot remove the ground");
    g_bodies.list.erase(g_bodies.list.begin() + static_cast<std::ptrdiff_t>(index));
}

/** Finds the lowest slot no ragdoll has. The oldest ragdoll gives way when all are taken. */
uint32_t free_slot() {
    if (g_bodies.list.size() >= kMaxBodies) {
        remove(0);
    }
    uint32_t slot = 0;
    while (std::any_of(g_bodies.list.begin(), g_bodies.list.end(),
                       [&](const Body &b) { return b.slot == slot; })) {
        ++slot;
    }
    return slot;
}

/** Creates the ragdoll of a character from its last two poses. */
void raise(Body body, const Track &track, const Skeleton &skeleton, const Affine &place) {
    body.slot = free_slot();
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
    auto joints = join(skeleton, limbs, track.now, names, body.slot);
    const MoTechRagdollEntry entry{before.data(), now.data(), now.size(), g_bodies.rate, kMaxSpin};
    require(motech_ragdoll_enter(&entry, joints.data(), joints.size()), "Cannot start a ragdoll");
    const MoTechRagdollDesc desc{joints.data(), joints.size()};
    require(plugin().ragdoll_create(g_bodies.world, &desc, &body.ragdoll),
            "Cannot create a ragdoll");
    body.ground = lay_ground(place, body.slot);
    g_bodies.list.push_back(std::move(body));
}

/** Finds the poses of an object. */
Track *track_of(uint32_t object) {
    const auto found = std::find_if(g_bodies.tracks.begin(), g_bodies.tracks.end(),
                                    [&](const Track &t) { return t.object == object; });
    return found == g_bodies.tracks.end() ? nullptr : &*found;
}

/** Hears of a kill. A character that was never drawn has no pose and dies the way the guest shows.
 */
void on_kill(uint32_t, uint32_t victim) {
    const auto prop = peek<uint32_t>(victim + kCharacterProp);
    if (!prop) {
        return;
    }
    const auto object = peek<uint32_t>(*prop + kPropObject);
    if (!object) {
        return;
    }
    const Track *track = track_of(*object);
    const auto place = placement(*prop);
    const bool moving = std::any_of(g_bodies.list.begin(), g_bodies.list.end(),
                                    [&](const Body &b) { return b.character == victim; });
    if (!track || !place || moving) {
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
    raise(std::move(body), *track, *skeleton, *place);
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
    Track *track = track_of(object);
    if (!track) {
        track = &g_bodies.tracks.emplace_back();
        track->object = object;
    }
    const bool known = track->model == *model && track->now.size() == poses.size();
    track->before = known ? std::move(track->now) : poses;
    track->now = std::move(poses);
    track->model = *model;
    track->idle = 0;
}

/** Writes the pose of a ragdoll over the pose the guest just made. Every matrix moves with the bone
 *  it hangs on, so the skin between two bones follows as well. */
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
    std::vector<Affine> moves;
    for (size_t i = 0; i < limbs.size(); ++i) {
        const auto animated = read_matrix(body.object, skeleton->bones[i].matrix);
        const auto undo =
            animated
                ? inverse({motech_vec3_normalize(animated->x), motech_vec3_normalize(animated->y),
                           motech_vec3_normalize(animated->z), animated->origin})
                : std::nullopt;
        if (!undo) {
            return;
        }
        moves.push_back(then(*undo, then(matrix_of(within(limbs[i], body.bones[i])), *back)));
    }
    for (const auto &[matrix, bone] : skeleton->matrices) {
        if (const auto old = read_matrix(body.object, matrix)) {
            write_matrix(body.object, matrix, then(*old, moves[static_cast<size_t>(bone)]));
        }
    }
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
    config.max_speed = kMaxSpeed;
    config.max_spin = kMaxSpin;
    config.max_kick = kMaxKick;
    config.rest_speed = kRestSpeed;
    config.rest_seconds = kRestSeconds;
    config.state_bytes = kWorldStateBytes;
    require(plugin().world_create(plugin().self, &config, &g_bodies.world),
            "Cannot open the world");
    g_bodies.rate = rate;
    game_set_body_hooks({on_kill, on_pose});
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
    std::erase_if(g_bodies.tracks, [](Track &t) { return ++t.idle > kPoseTicks; });
    require(plugin().step(g_bodies.world), "Cannot step the bodies");
}

size_t count() {
    return g_bodies.list.size();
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
    guest::walk_list(io, g_bodies.tracks, [](guest::StateIo &at, Track &t) {
        guest::fields(at, t.object, t.model, t.idle);
        guest::walk_list(at, t.before, walk_pose);
        guest::walk_list(at, t.now, walk_pose);
    });
    guest::walk_list(io, g_bodies.list, [](guest::StateIo &at, Body &b) {
        guest::fields(at, b.character, b.prop, b.object, b.model, b.age, b.slot, b.dead, b.ragdoll,
                      b.ground);
        guest::walk_list(at, b.bones, walk_pose);
    });
}
} // namespace dfs::bodies

void walk_bodies(dfs::guest::StateIo &io) {
    dfs::bodies::walk(io);
}
