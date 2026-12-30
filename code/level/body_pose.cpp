// SPDX-License-Identifier: GPL-3.0-or-later
#include "body_pose.h"
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace df::level {
namespace {
/** The numbers of a key: a place and then a turn. */
constexpr size_t kKeyFloats = 7, kTurnAt = 3;

/** Two frames of a clip and how far the time is from the first to the second. */
struct Between {
    size_t first = 0, second = 0;
    float share = 0;
};

/** Finds the frames around a time. */
Between frames_at(const MoTechClip &clip, float seconds) {
    const auto last = static_cast<float>(clip.frames - 1);
    if (!(last > 0)) {
        return {};
    }
    const float gone = std::max(seconds, 0.0f) * clip.rate;
    const float frame = clip.loop ? std::fmod(gone, last) : std::min(gone, last);
    const auto first = static_cast<size_t>(frame);
    return {first, std::min(first + 1, static_cast<size_t>(clip.frames - 1)),
            frame - static_cast<float>(first)};
}

/** The place and the turn of a joint in one frame. */
Stand key_of(const MoTechClip &clip, size_t joints, size_t frame, size_t joint) {
    const float *key = clip.keys + (frame * joints + joint) * kKeyFloats;
    const float *turn = key + kTurnAt;
    std::array<float, kQuaternionFloats> spin{};
    std::copy_n(turn, kQuaternionFloats, spin.begin());
    const auto [x, y, z, w] = spin;
    return {motech_vec3(key[0], key[1], key[2]), {x, y, z, w}};
}

/** A joint between two frames. The turn takes the short way. */
Stand mixed(const Stand &a, const Stand &b, float share) {
    const float dot =
        a.turn.x * b.turn.x + a.turn.y * b.turn.y + a.turn.z * b.turn.z + a.turn.w * b.turn.w;
    const float to = dot < 0 ? -share : share;
    const float from = 1 - share;
    return {
        motech_vec3_add(motech_vec3_scale(a.place, from), motech_vec3_scale(b.place, share)),
        motech_quat_normalize({a.turn.x * from + b.turn.x * to, a.turn.y * from + b.turn.y * to,
                               a.turn.z * from + b.turn.z * to, a.turn.w * from + b.turn.w * to})};
}

/** Every joint of a clip at a time, in the space of the character. */
std::vector<Stand> joints_at(const MoTechRig &rig, const MoTechClip &clip, float seconds) {
    const Between at = frames_at(clip, seconds);
    std::vector<Stand> out;
    for (size_t i = 0; i < rig.joint_count; ++i) {
        const Stand own = mixed(key_of(clip, rig.joint_count, at.first, i),
                                key_of(clip, rig.joint_count, at.second, i), at.share);
        const int32_t parent = rig.joints[i].parent;
        const Stand above = parent < 0 ? Stand{} : out.at(static_cast<size_t>(parent));
        out.push_back({motech_vec3_add(above.place, motech_quat_rotate(above.turn, own.place)),
                       motech_quat_normalize(motech_quat_mul(above.turn, own.turn))});
    }
    return out;
}

/** The turn that undoes a turn of length one. */
MoTechQuat undone(MoTechQuat turn) {
    return {-turn.x, -turn.y, -turn.z, turn.w};
}
} // namespace

MoTechPose pose_of(const BonePose &bone) {
    const auto [x, y, z, w] = bone.turn;
    return {motech_vec3(bone.place[0], bone.place[1], bone.place[2]), {x, y, z, w}};
}

BonePose bone_of(const MoTechPose &pose) {
    const auto &[at, turn] = pose;
    return {{at.x, at.y, at.z}, {turn.x, turn.y, turn.z, turn.w}};
}

BodyPoser::BodyPoser(const MoTechRig &rig, const MoTechDoll &doll, const BodyPose &rest)
    : rig_(rig), match_(match_body(rig, doll, places_of(rest))), rest_(rest) {}

BodyPose BodyPoser::at(const MoTechClip &clip, float seconds) const {
    const std::vector<Stand> joints = joints_at(rig_, clip, seconds);
    BodyPose out;
    std::array<MoTechQuat, kBodyBones> moved{}; // how each bone turned from its rest
    for (size_t bone = 0; bone < kBodyBones; ++bone) {
        const int above = kBodyAbove.at(bone), joint = match_.joint.at(bone);
        const auto parent = static_cast<size_t>(std::max(above, 0));
        moved[bone] = above == kNoBone ? MoTechQuat{0, 0, 0, 1} : moved[parent];
        if (joint != kNoBone) {
            // The skin went from the joint to the bone by the turn of the fit, so that goes first.
            const auto index = static_cast<size_t>(joint);
            moved[bone] = motech_quat_normalize(motech_quat_mul(
                motech_quat_mul(joints[index].turn, undone(match_.stands[index].turn)),
                undone(match_.turn[bone])));
        }
        MoTechVec3 place = motech_vec3_scale(
            joints[static_cast<size_t>(std::max(match_.joint[kHips], 0))].place, match_.size);
        if (above != kNoBone) {
            const MoTechVec3 step =
                motech_vec3_sub(pose_of(rest_[bone]).position, pose_of(rest_[parent]).position);
            place = motech_vec3_add(pose_of(out[parent]).position,
                                    motech_quat_rotate(moved[parent], step));
        }
        const MoTechQuat turn =
            motech_quat_normalize(motech_quat_mul(moved[bone], pose_of(rest_[bone]).rotation));
        out[bone] = bone_of({place, turn});
    }
    return out;
}

} // namespace df::level
