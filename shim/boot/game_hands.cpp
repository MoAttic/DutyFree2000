// SPDX-License-Identifier: GPL-3.0-or-later
// The arms and the head of a living character on its aim, through the MoTech character blend.
#include "boot/game_hands.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

extern "C" {
#include <motech/character_blend.h>
}

namespace dfs::hands {
namespace {
using figure::peek;

// ---- where the guest keeps these, the same in all three editions
/** From a prop: its type and the record of its character. */
constexpr uint32_t kPropType = 8, kPropCharacter = 352;
/** From a character: its left and right gun props. */
constexpr std::array<uint32_t, 2> kGun = {332, 440};
/** From a character: its aim pitch and heading in degrees, and its state. */
constexpr uint32_t kAimPitch = 2968, kHeading = 2972, kState = 0xa9c, kDeadState = 16;
/** From a held prop: the object it follows, the matrix of that object and its grip bits. */
constexpr uint32_t kHolder = 188, kHolderMatrix = 192, kGripBits = 196;
/** From an object: its bone table, and in that the matrices of the head and of the left hand. */
constexpr uint32_t kObjectBones = 92, kHeadMatrix = 20, kLeftHandMatrix = 24;
constexpr size_t kLeft = 0, kRight = 1;
/** The types of a held prop by the grip the guest gives them, and the grip bits of the two hands,
 *  one of which a side grip needs. */
constexpr int32_t kSideGrip = 16, kSideGripToo = 32, kDownGrip = 64, kPlainGrip = 1,
                  kPlainGripToo = 2048, kEitherHandGrip = 3;

/** A gun is turned in full up to 20 degrees from the aim and not at all past 40, by the cosines. */
constexpr float kFullCosine = 0.93969262f, kNoCosine = 0.76604444f;
/** A gun this near the aim keeps the bytes of its animation, by the cosine. */
constexpr float kOnAim = 0.99995f;
/** The left hand holds the gun of the right one when it lies this far along the barrel and this
 *  near its line, in meters. */
constexpr float kBehind = -0.1f, kAhead = 0.7f, kBeside = 0.25f;
/** Where an aim target stands, far enough that every gun points the same way, in meters. */
constexpr float kFar = 100.0f;
/** The sine below which an arm counts as straight, times the lengths of its bones. */
constexpr float kStraight = 1e-3f;

/** Throws when a MoTech call did not succeed. */
void require(int status, const char *what) {
    if (status < 0) {
        throw std::runtime_error(std::string(what) + ": " + motech_status_name(status));
    }
}

/** A shoulder, an elbow and a hand. */
struct Arm {
    size_t start, middle, end;
};
/** A gun in a hand: the arm that holds it and its barrel in the space of the hand. */
struct Gun {
    Arm arm;
    MoTechVec3 barrel;
};
/** The arm of a free left hand that holds the gun of the right one, and its pose as the right hand
 *  sees it. */
struct Support {
    Arm arm;
    MoTechPose grip;
};
/** How a barrel lay before it was turned, and how far it was turned. */
struct Turned {
    MoTechVec3 barrel;
    float weight;
};

/** The bone that owns a matrix. */
std::optional<size_t> bone_of(const figure::Skeleton &skeleton, int32_t matrix) {
    for (size_t i = 0; i < skeleton.bones.size(); ++i) {
        if (skeleton.bones[i].matrix == matrix) {
            return i;
        }
    }
    return {};
}

/** The bone whose matrix the bone table of an object names at a place. */
std::optional<size_t> named_bone(const Posed &posed, uint32_t place) {
    const auto table = peek<uint32_t>(posed.object + kObjectBones);
    const auto matrix = table ? peek<int32_t>(*table + place) : std::nullopt;
    return matrix ? bone_of(posed.skeleton, *matrix) : std::nullopt;
}

/** The arm that ends in a hand. Empty when the hand hangs on fewer than two bones. */
std::optional<Arm> arm_of(const figure::Skeleton &skeleton, size_t end) {
    const int middle = skeleton.bones[end].parent;
    const int start = middle < 0 ? -1 : skeleton.bones[static_cast<size_t>(middle)].parent;
    if (start < 0) {
        return {};
    }
    return Arm{static_cast<size_t>(start), static_cast<size_t>(middle), end};
}

/** How the guest lays a gun of a type into a hand: its barrel, the z axis of the gun, in the space
 *  of the hand. Empty for a type that the guest gives no grip. */
std::optional<MoTechVec3> barrel_of(int32_t type, int32_t grips) {
    switch (type) {
    case kSideGrip:
    case kSideGripToo:
        if ((grips & kEitherHandGrip) == 0) {
            return {};
        }
        return motech_vec3(1, 0, 0);
    case kDownGrip:
        return motech_vec3(0, -1, 0);
    case kPlainGrip:
    case kPlainGripToo:
        return motech_vec3(0, 0, 1);
    default:
        return {};
    }
}

/** The gun prop that a hand of a character holds, zero for none. */
uint32_t gun_prop(uint32_t character, size_t side) {
    return peek<uint32_t>(character + kGun[side]).value_or(0);
}

/** The gun of a hand, when it follows this object. */
std::optional<Gun> gun_of(const Posed &posed, uint32_t character, size_t side) {
    const uint32_t prop = gun_prop(character, side);
    if (prop == 0 || peek<uint32_t>(prop + kHolder) != posed.object) {
        return {};
    }
    const auto matrix = peek<int32_t>(prop + kHolderMatrix);
    const auto type = peek<int32_t>(prop + kPropType);
    const auto grips = peek<int32_t>(prop + kGripBits);
    const auto hand = matrix ? bone_of(posed.skeleton, *matrix) : std::nullopt;
    const auto arm = hand ? arm_of(posed.skeleton, *hand) : std::nullopt;
    const auto barrel = type && grips ? barrel_of(*type, *grips) : std::nullopt;
    if (!arm || !barrel) {
        return {};
    }
    return Gun{*arm, *barrel};
}

/** The aim of a character, of length one, in its own space. */
std::optional<MoTechVec3> aim_of(uint32_t character, const figure::Affine &place) {
    const auto pitch = peek<float>(character + kAimPitch);
    const auto heading = peek<float>(character + kHeading);
    const bool unread = !pitch || !heading;
    if (unread || !std::isfinite(*pitch) || !std::isfinite(*heading)) {
        return {};
    }
    const auto [up, level] = figure::sine_cosine(*pitch);
    const auto [east, north] = figure::sine_cosine(*heading);
    const MoTechVec3 aim = motech_vec3(east * level, up, north * level);
    return motech_vec3_normalize(motech_vec3(motech_vec3_dot(aim, place.x),
                                             motech_vec3_dot(aim, place.y),
                                             motech_vec3_dot(aim, place.z)));
}

/** The bones of one character and the joints that moved. */
class Figure {
    const figure::Skeleton &skeleton;
    std::vector<int32_t> parents;
    std::vector<MoTechPose> &bones;
    std::vector<bool> &moved;
    MoTechCharacterBlend living{};

    /** Runs a solver over the local pose and takes what it turned. */
    template <class Solve> void solve(size_t first, const Solve &turn) {
        std::vector<MoTechTransform> pose = figure::local_pose(skeleton, bones);
        const MoTechCharacterFigure figure{parents.data(), pose.data(), pose.size()};
        require(turn(figure), "Cannot turn an arm");
        bones = figure::place_pose(skeleton, pose);
        figure::mark_below(skeleton, first, moved);
    }

  public:
    Figure(const figure::Skeleton &of, std::vector<MoTechPose> &pose, std::vector<bool> &marks)
        : skeleton(of), parents(figure::parents_of(of)), bones(pose), moved(marks) {
        require(motech_character_blend_init(&living, 1), "Cannot set up a blend");
    }

    const MoTechPose &at(size_t bone) const {
        return bones[bone];
    }

    /** Turns a joint so that the ray which leaves `from` along `way` goes along the aim. Both are
     *  in the space of the character. */
    void point(size_t joint, MoTechVec3 from, MoTechVec3 way, MoTechVec3 aim, float weight) {
        const MoTechPose held = bones[joint];
        const MoTechQuat back = motech_quat_inverse(held.rotation);
        const MoTechVec3 forward = motech_vec3_normalize(motech_quat_rotate(back, way));
        const MoTechVec3 aside =
            std::fabs(forward.x) < 0.5f ? motech_vec3(1, 0, 0) : motech_vec3(0, 1, 0);
        const MoTechVec3 up = motech_vec3_normalize(motech_vec3_cross(forward, aside));
        const MoTechVec3 target = motech_vec3_add(from, motech_vec3_scale(aim, kFar));
        const MoTechVec3 start = motech_quat_rotate(back, motech_vec3_sub(from, held.position));
        // The pole is where the up axis points now, so the joint does not roll about the aim.
        const MoTechAimIk ik{static_cast<uint32_t>(joint),
                             target,
                             motech_quat_rotate(held.rotation, up),
                             forward,
                             up,
                             start,
                             weight};
        solve(joint, [&](const MoTechCharacterFigure &figure) {
            return motech_character_blend_aim(&living, &figure, &ik);
        });
    }

    /** Reaches a hand for a pose, its elbow staying on its side. */
    void hold(const Arm &arm, const MoTechPose &grip) {
        const MoTechPose elbow = bones[arm.middle];
        const MoTechVec3 up = motech_vec3_sub(bones[arm.start].position, elbow.position);
        const MoTechVec3 down = motech_vec3_sub(bones[arm.end].position, elbow.position);
        const MoTechVec3 across = motech_vec3_cross(up, down);
        const float size = motech_vec3_length(up) * motech_vec3_length(down);
        const bool straight = motech_vec3_length(across) <= kStraight * size;
        // A straight arm bends its elbow down and back.
        const MoTechVec3 axis = straight ? motech_vec3(1, 0, 0) : motech_vec3_normalize(across);
        const MoTechVec3 pole = straight ? motech_vec3(0, -1, -1) : motech_vec3_add(up, down);
        const MoTechVec3 hinge = motech_quat_rotate(motech_quat_inverse(elbow.rotation), axis);
        const MoTechTwoBoneIk ik{
            static_cast<uint32_t>(arm.start),
            static_cast<uint32_t>(arm.middle),
            static_cast<uint32_t>(arm.end),
            grip.position,
            motech_vec3_normalize(motech_vec3_scale(pole, straight ? 1.0f : -1.0f)),
            motech_vec3_normalize(hinge),
            1,
            1};
        solve(arm.start, [&](const MoTechCharacterFigure &figure) {
            return motech_character_blend_grip(&living, &figure, &ik, grip.rotation);
        });
    }
};

/** The left hand on the gun of the right one. Empty when it holds a gun of its own or is not at
 *  this one. */
std::optional<Support> support_of(const Posed &posed, uint32_t character, const Gun &gun,
                                  const std::vector<MoTechPose> &bones) {
    const auto hand = named_bone(posed, kLeftHandMatrix);
    const auto arm = hand ? arm_of(posed.skeleton, *hand) : std::nullopt;
    if (!arm || gun_prop(character, kLeft) != 0 || arm->end == gun.arm.end) {
        return {};
    }
    const MoTechPose &main = bones[gun.arm.end], &other = bones[arm->end];
    const MoTechVec3 barrel = motech_quat_rotate(main.rotation, gun.barrel);
    const MoTechVec3 to = motech_vec3_sub(other.position, main.position);
    const float along = motech_vec3_dot(to, barrel);
    const float beside = motech_vec3_length(motech_vec3_sub(to, motech_vec3_scale(barrel, along)));
    if (along < kBehind || along > kAhead || beside > kBeside) {
        return {};
    }
    const MoTechQuat back = motech_quat_inverse(main.rotation);
    return Support{*arm,
                   {motech_quat_rotate(back, to),
                    motech_quat_normalize(motech_quat_mul(back, other.rotation))}};
}

/** Turns the arm of one gun to the aim. Empty when the gun stays as it is animated. */
std::optional<Turned> turn_gun(Figure &figure, const Gun &gun, MoTechVec3 aim) {
    const MoTechPose hand = figure.at(gun.arm.end);
    const MoTechVec3 barrel = motech_quat_rotate(hand.rotation, gun.barrel);
    const float cosine = motech_vec3_dot(barrel, aim);
    const float weight = std::clamp((cosine - kNoCosine) / (kFullCosine - kNoCosine), 0.0f, 1.0f);
    if (weight <= 0 || cosine >= kOnAim) {
        return {};
    }
    figure.point(gun.arm.start, hand.position, barrel, aim, weight);
    return Turned{barrel, weight};
}

/** Turns the right arm with its gun, and lets a supporting left hand go with it. */
std::optional<Turned> turn_right(Figure &figure, const Posed &posed, uint32_t character,
                                 const std::vector<MoTechPose> &bones, MoTechVec3 aim) {
    const auto gun = gun_of(posed, character, kRight);
    if (!gun) {
        return {};
    }
    const auto support = support_of(posed, character, *gun, bones);
    const auto turned = turn_gun(figure, *gun, aim);
    if (turned && support) {
        const MoTechPose hand = figure.at(gun->arm.end);
        figure.hold(
            support->arm,
            {motech_vec3_add(hand.position,
                             motech_quat_rotate(hand.rotation, support->grip.position)),
             motech_quat_normalize(motech_quat_mul(hand.rotation, support->grip.rotation))});
    }
    return turned;
}
} // namespace

void aim(const Posed &posed, std::vector<MoTechPose> &bones, std::vector<bool> &moved) {
    const auto character = peek<uint32_t>(posed.prop + kPropCharacter);
    const auto state = character ? peek<uint32_t>(*character + kState) : std::nullopt;
    if (!state || *character == 0 || *state == kDeadState) {
        return;
    }
    const auto way = aim_of(*character, posed.place);
    if (!way) {
        return;
    }
    Figure figure(posed.skeleton, bones, moved);
    auto turned = turn_right(figure, posed, *character, bones, *way);
    if (const auto gun = gun_of(posed, *character, kLeft)) {
        const auto other = turn_gun(figure, *gun, *way);
        turned = turned ? turned : other;
    }
    const auto head = turned ? named_bone(posed, kHeadMatrix) : std::nullopt;
    if (head) {
        figure.point(*head, figure.at(*head).position, turned->barrel, *way, turned->weight);
    }
}
} // namespace dfs::hands
