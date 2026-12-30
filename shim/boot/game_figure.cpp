// SPDX-License-Identifier: GPL-3.0-or-later
// The parts and the matrices of a character as the guest keeps them.
#include "boot/game_figure.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace dfs::figure {
namespace {
/** From a prop: its position and its turn in degrees. From an object: its matrices. */
constexpr uint32_t kPropPosition = 48, kPropDrawnTurn = 76, kPropTurn = 80, kObjectMatrices = 4;
/** One part: its bytes, and where its matrix, its first child and its next sibling stand. */
constexpr uint32_t kPartBytes = 80, kPartMatrix = 1, kPartChild = 3, kPartNext = 4;
/** The type of a part that is a bone, of one that joins the skin of its first child to its parent,
 *  and of one whose children belong to another tree. */
constexpr int kBonePart = 0, kJoinPart = 2, kClosedPart = 3;
constexpr uint32_t kMatrixBytes = 64, kMatrixRow = 4;
constexpr size_t kMatrixFloats = 16, kOriginRow = 3;
constexpr int kMaxParts = 127;

/** Turns a direction by a matrix. */
MoTechVec3 turn(const Affine &m, MoTechVec3 v) {
    return motech_vec3_add(
        motech_vec3_add(motech_vec3_scale(m.x, v.x), motech_vec3_scale(m.y, v.y)),
        motech_vec3_scale(m.z, v.z));
}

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

/** A skin join that waits for the bone below it: its place among the followers and that part. */
struct Join {
    size_t follower;
    int child;
};

/** Adds a part to a skeleton and gives the bone that its children hang on. A second tree beside the
 *  first bone hangs on that one, since a ragdoll has a single root. */
int add_part(Skeleton &out, std::vector<Join> &joins, const Part &part, int bone) {
    if (part.matrix < 0) {
        return bone;
    }
    if (part.type == kBonePart) {
        out.bones.push_back({part.matrix, out.bones.empty() ? -1 : std::max(bone, 0)});
        bone = static_cast<int>(out.bones.size()) - 1;
    }
    if (part.type == kJoinPart && part.child >= 0) {
        joins.push_back({out.matrices.size(), part.child});
    }
    out.matrices.push_back({part.matrix, std::max(bone, 0)});
    return bone;
}

/** Hands every skin join to the bone of its first child. The guest fills the matrix of a join from
 *  that bone, not from the one the join hangs on. */
void hand_down(Skeleton &out, uint32_t first, std::span<const Join> joins) {
    for (const Join &join : joins) {
        const auto child = read_part(first, join.child);
        if (!child || child->type != kBonePart) {
            continue;
        }
        for (size_t i = 0; i < out.bones.size(); ++i) {
            if (out.bones[i].matrix == child->matrix) {
                Follower &follower = out.matrices[join.follower];
                follower.bone = static_cast<int>(i);
                follower.join = true;
            }
        }
    }
}

/** Leaves each matrix with one follower, the bone that owns it when there is one. A closed part may
 *  name the matrix of a bone, and a matrix that is listed twice would be moved twice. */
void follow_once(Skeleton &out) {
    std::vector<Follower> once;
    for (const Follower &f : out.matrices) {
        const auto held = std::find_if(once.begin(), once.end(),
                                       [&](const Follower &o) { return o.matrix == f.matrix; });
        if (held == once.end()) {
            once.push_back(f);
        } else if (out.bones[static_cast<size_t>(f.bone)].matrix == f.matrix) {
            *held = f;
        }
    }
    out.matrices = std::move(once);
}

/** The guest address of one matrix of an object. */
std::optional<uint32_t> matrix_address(uint32_t object, int index) {
    const auto matrices = peek<uint32_t>(object + kObjectMatrices);
    if (!matrices || *matrices == 0) {
        return {};
    }
    return *matrices + static_cast<uint32_t>(index) * kMatrixBytes;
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
} // namespace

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
/** Gives the pose of a matrix, without its scale. */
MoTechPose pose_of(const Affine &m) {
    const MoTechVec3 x = motech_vec3_normalize(m.x);
    const MoTechVec3 z = motech_vec3_normalize(motech_vec3_cross(x, m.y));
    return {m.origin, rotation_of(x, motech_vec3_cross(z, x), z)};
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
    std::vector<Join> joins;
    for (int seen = 0; !open.empty(); ++seen) {
        const Visit at = open.back();
        open.pop_back();
        // A tree visits each part once, so more visits than parts mean a circle.
        const auto part =
            seen < *parts && at.part < *parts ? read_part(first, at.part) : std::nullopt;
        if (!part) {
            return {};
        }
        const int bone = add_part(out, joins, *part, at.bone);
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
    hand_down(out, first, joins);
    follow_once(out);
    return out;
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

/** By their series, since the library functions may differ between two machines of a match. */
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

std::vector<MoTechPose> read_bones(uint32_t object, const Skeleton &skeleton) {
    std::vector<MoTechPose> bones;
    for (const Bone &bone : skeleton.bones) {
        const auto m = read_matrix(object, bone.matrix);
        if (!m || !inverse(*m)) {
            return {};
        }
        bones.push_back(pose_of(*m));
    }
    return bones;
}

std::vector<int32_t> parents_of(const Skeleton &skeleton) {
    std::vector<int32_t> parents;
    for (const Bone &bone : skeleton.bones) {
        parents.push_back(bone.parent);
    }
    return parents;
}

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

void mark_below(const Skeleton &skeleton, size_t start, std::vector<bool> &moved) {
    moved[start] = true;
    for (size_t i = start + 1; i < moved.size(); ++i) {
        const int parent = skeleton.bones[i].parent;
        if (parent >= 0 && moved[static_cast<size_t>(parent)]) {
            moved[i] = true;
        }
    }
}

/** Where a prop stands, turned by the angle that it holds at an offset. */
static std::optional<Affine> placed(uint32_t prop, uint32_t angle) {
    const auto position = peek<MoTechVec3>(prop + kPropPosition);
    const auto degrees = peek<float>(prop + angle);
    const bool unread = !position || !degrees;
    const bool adrift = unread || !std::isfinite(*degrees) || !std::isfinite(position->x);
    if (adrift || !std::isfinite(position->y) || !std::isfinite(position->z)) {
        return {};
    }
    const auto [s, c] = sine_cosine(*degrees);
    return Affine{{c, 0, -s}, {0, 1, 0}, {s, 0, c}, *position};
}

std::optional<Affine> placement(uint32_t prop) {
    return placed(prop, kPropTurn);
}

std::optional<Affine> drawn_placement(uint32_t prop) {
    return placed(prop, kPropDrawnTurn);
}

void move_bones(uint32_t object, const Skeleton &skeleton,
                std::span<const std::optional<Affine>> places) {
    std::vector<std::optional<Affine>> moves(places.size());
    for (size_t i = 0; i < places.size(); ++i) {
        const auto animated = read_matrix(object, skeleton.bones[i].matrix);
        const auto undo =
            animated
                ? inverse({motech_vec3_normalize(animated->x), motech_vec3_normalize(animated->y),
                           motech_vec3_normalize(animated->z), animated->origin})
                : std::nullopt;
        if (!undo) {
            return;
        }
        if (const auto &place = places[i]) {
            moves[i] = then(*undo, *place);
        }
    }
    for (const auto &[matrix, bone, join] : skeleton.matrices) {
        const auto index = static_cast<size_t>(bone);
        const auto &move = moves[index];
        const auto held = move ? read_matrix(object, matrix) : std::nullopt;
        if (!held) {
            continue;
        }
        Affine moved = then(*held, *move);
        if (const auto &place = places[index]; join && place) {
            moved.origin = place->origin;
        }
        write_matrix(object, matrix, moved);
    }
}
} // namespace dfs::figure
