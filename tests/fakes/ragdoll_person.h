// SPDX-License-Identifier: GPL-3.0-or-later
// A made up character for the ragdoll tests. Its parts, matrices, object and prop lie in guest
// memory the way the game lays them out. An offset places a further person beside the first.
#pragma once
#include "ee/guest.h"
#include "g_public.h"
#include "level.h"
#include "ps2_runtime.h"
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>

namespace dfs::test::person {
using U = uint32_t;
constexpr U kCharacter = 0x100000, kProp = 0x110000, kObject = 0x111000, kMatrices = 0x112000;
/** Its bone table, the matrix of each bone, its skeleton and the rest pose of that. */
constexpr U kBones = 0x121000, kBoneMatrices = 0x121100, kSkeleton = 0x121200, kRest = 0x121300;
constexpr U kModel = 0x120000, kState = kCharacter + 0xa9c;
/** The bytes one person takes, from its character on. */
constexpr U kPersonBytes = 0x30000;
/** Where the number of the playing animation lies. */
constexpr U kAnimation = kObject + 96;
/** The ticks a death follows its clip at the NTSC rate, 0.4 s. The step after them releases it. */
constexpr int kClipTicks = 24;
/** The state of a dead character. */
constexpr U kDead = 16;
constexpr float kFloor = 3.0f, kTurn = 90.0f;

/** One part of the made up person: its type, its links and where its bone stands. */
struct Part {
    int8_t type, matrix, parent, child, next;
    std::array<float, 3> place;
};
// hips, a skin, chest, head, two arms with hands, two legs with feet. The skin hangs between hips
// and chest.
constexpr Part kPerson[] = {
    {0, 0, -1, 1, -1, {0, 1.0f, 0}},       {2, 1, 0, 2, 6, {0, 1.1f, 0}},
    {0, 2, 1, 3, -1, {0, 1.3f, 0}},        {0, 3, 2, -1, 4, {0, 1.6f, 0}},
    {0, 4, 2, 5, 8, {0.2f, 1.45f, 0}},     {0, 5, 4, -1, -1, {0.5f, 1.45f, 0}},
    {0, 6, 0, 7, 10, {0.1f, 0.95f, 0}},    {0, 7, 6, -1, -1, {0.1f, 0.5f, 0}},
    {0, 8, 2, 9, -1, {-0.2f, 1.45f, 0}},   {0, 9, 8, -1, -1, {-0.5f, 1.45f, 0}},
    {0, 10, 0, 11, -1, {-0.1f, 0.95f, 0}}, {0, 11, 10, -1, -1, {-0.1f, 0.5f, 0}},
};
constexpr U kParts = std::size(kPerson);

/** Writes a value into guest memory. */
template <class T> void put(U at, T value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}
/** Reads a value from guest memory. */
template <class T> T get(U at) {
    T value;
    std::memcpy(&value, g_ram + at, sizeof value);
    return value;
}

/** The bones in the order the guest walks them, children first. The skin is none. */
constexpr std::array<U, kParts - 1> kWalk = {0, 2, 3, 4, 5, 8, 9, 6, 7, 10, 11};
/** The parts that the bone table names: the head, the left and the right hand. */
constexpr U kHead = 3, kLeftHand = 5, kRightHand = 9;

/** Lays out what the guest knows of the anatomy: which matrix is which bone, and the pose the model
 *  was bound in, which stands upright with its arms out. */
inline void lay_anatomy(U offset = 0) {
    put(kObject + offset + 88, kSkeleton + offset);
    put(kObject + offset + 92, kBones + offset);
    put(kSkeleton + offset + 4, kRest + offset);
    put(kBones + offset, kBoneMatrices + offset);
    put(kBones + offset + 20, kHead);
    put(kBones + offset + 24, kLeftHand);
    put(kBones + offset + 28, kRightHand);
    for (U i = 0; i < kWalk.size(); ++i) {
        const Part &p = kPerson[kWalk[i]];
        // The skin is no bone, so what hangs on it hangs on the hips.
        const int parent = p.parent == 1 ? 0 : p.parent;
        const auto from = parent < 0 ? std::array<float, 3>{} : kPerson[parent].place;
        put(kBoneMatrices + offset + i * 4, U(p.matrix));
        put(kRest + offset + i * 28,
            std::array<float, 7>{p.place[0] - from[0], p.place[1] - from[1], p.place[2] - from[2],
                                 0, 0, 0, 1});
    }
}

/** Lays the character into guest memory, alive, on a wide level floor at its feet. */
inline void lay_out(U offset = 0) {
    level::lay({level::flat(-40.0f, 60.0f, -54.0f, 46.0f, kFloor)});
    std::memset(g_ram + kCharacter + offset, 0, kPersonBytes);
    put(kCharacter + offset + 3020, kProp + offset);
    put(kState + offset, U{0});
    put(kProp + offset + 32, kObject + offset);
    put(kProp + offset + 48, std::array<float, 3>{10.0f, kFloor, -4.0f});
    put(kProp + offset + 80, kTurn);
    put(kObject + offset, kModel + offset);
    put(kObject + offset + 4, kMatrices + offset);
    put(kModel + offset, kParts);
    put(kModel + offset + 4, kParts);
    lay_anatomy(offset);
    for (U i = 0; i < kParts; ++i) {
        const Part &p = kPerson[i];
        const U at = kModel + offset - kParts * 80 + i * 80;
        put(at, std::array<int8_t, 5>{p.type, p.matrix, p.parent, p.child, p.next});
    }
}

/** What the guest does in each frame: it rebuilds every matrix from the animation, which here walks
 *  forward at a speed and may leave the ground, and then the game tells the listener. */
inline void animate(float forward, U offset = 0, float raised = 0) {
    for (U i = 0; i < kParts; ++i) {
        const auto &p = kPerson[i].place;
        const std::array<float, 16> m = {
            1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, p[0], p[1] + raised, p[2] + forward, 1};
        put(kMatrices + offset + i * 64, m);
    }
    if (const auto posed = game_body_hooks().posed) {
        posed(kObject + offset, kProp + offset);
    }
}

/** Where the bone of a part stands in the space of the character. */
inline std::array<float, 3> origin(U part, U offset = 0) {
    return get<std::array<float, 3>>(kMatrices + offset + part * 64 + 48);
}

/** Kills the character the way the game does. */
inline void kill(U offset = 0) {
    game_body_hooks().killed(0, kCharacter + offset, {});
    put(kState + offset, kDead);
}
} // namespace dfs::test::person
