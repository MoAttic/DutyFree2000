// SPDX-License-Identifier: GPL-3.0-or-later
// How hard each weapon of the guest pushes a body. A row is one weapon of the guest, the number its
// kill statistics count, which is one gun or a pair of the same gun. The gun and its bullet type
// are those of the guest's own tables, and no text of the disc is kept here.
#pragma once
#include <cstdint>
#include <iterator>
#include <optional>

namespace dfs::impulse {
/** How a weapon moves what it kills. */
struct Weapon {
    int gun;     // the gun in each hand, -1 for none
    int bullet;  // the bullet type of that gun, 0 for none. 8 to 18 explode
    float limb;  // the push on the struck limb, in newton seconds
    float speed; // the speed it gives the whole body, in meters per second
    float lift;  // the share of the push that goes up
    float blast; // the push of its explosion at the centre, in newton seconds, 0 for none
};

// Melee, then single and paired guns in the order of the guest. A pair pushes half as hard again.
inline constexpr Weapon kWeapons[] = {
    {-1, 0, 35, 1.4f, 0.10f, 0},    // bare hands
    {0, 2, 15, 0.6f, 0.00f, 0},     // pistol
    {0, 2, 23, 0.9f, 0.00f, 0},     // pistol pair
    {1, 3, 12, 0.5f, 0.00f, 0},     // automatic
    {1, 3, 18, 0.8f, 0.00f, 0},     // automatic pair
    {2, 3, 14, 0.6f, 0.00f, 0},     // automatic
    {3, 3, 55, 2.6f, 0.10f, 0},     // scoped rifle
    {4, 5, 20, 1.0f, 0.10f, 0},     // energy
    {5, 6, 22, 1.1f, 0.10f, 0},     // energy
    {6, 7, 14, 0.7f, 0.05f, 0},     // energy automatic
    {7, 2, 18, 0.8f, 0.00f, 0},     // sidearm
    {8, 8, 30, 1.8f, 0.35f, 110},   // explosive launcher
    {9, 2, 17, 0.7f, 0.00f, 0},     // pistol
    {9, 2, 26, 1.1f, 0.00f, 0},     // pistol pair
    {10, 3, 12, 0.6f, 0.00f, 0},    // heavy automatic
    {10, 3, 18, 0.9f, 0.00f, 0},    // heavy automatic pair
    {11, 11, 30, 1.8f, 0.40f, 100}, // explosive launcher
    {12, 5, 50, 2.4f, 0.10f, 0},    // scoped rifle
    {14, 16, 0, 0.0f, 0.00f, 100},  // mine
    {15, 14, 0, 0.0f, 0.00f, 100},  // mine
    {16, 15, 0, 0.0f, 0.00f, 100},  // mine
    {18, 17, 0, 0.0f, 0.00f, 130},  // charge
    {19, 2, 14, 0.6f, 0.00f, 0},    // automatic
    {19, 2, 21, 0.9f, 0.00f, 0},    // automatic pair
    {20, 4, 60, 3.0f, 0.20f, 0},    // spread
    {21, 2, 10, 0.5f, 0.00f, 0},    // light automatic
    {21, 2, 15, 0.8f, 0.00f, 0},    // light automatic pair
    {22, 4, 60, 3.0f, 0.20f, 0},    // spread
    {23, 2, 35, 1.6f, 0.05f, 0},    // heavy pistol
    {23, 2, 53, 2.4f, 0.05f, 0},    // heavy pistol pair
    {24, 4, 60, 3.0f, 0.20f, 0},    // spread
    {24, 4, 80, 4.0f, 0.25f, 0},    // spread pair
    {25, 19, 40, 1.2f, 0.10f, 0},   // thrown
};
inline constexpr int kWeaponCount = static_cast<int>(std::size(kWeapons));

/** An explosion that no weapon row names, as of a barrel, in newton seconds. */
inline constexpr float kWorldBlast = 100.0f;
/** A blast lifts by this share of its push, and no body takes more than this of one. */
inline constexpr float kBlastLift = 0.5f, kBlastMost = 150.0f;
/** A blast reaches this much farther than its damage, within these meters. */
inline constexpr float kBlastReach = 1.5f, kBlastNearest = 3.0f, kBlastFarthest = 10.0f;

/** The row of a weapon number of the guest. Empty for a number that names none. */
inline std::optional<Weapon> weapon(int32_t number) {
    if (number < 0 || number >= kWeaponCount) {
        return {};
    }
    return kWeapons[number];
}
} // namespace dfs::impulse
