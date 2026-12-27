// SPDX-License-Identifier: GPL-3.0-or-later
// The arms and the head of a made up character on a made up aim. Guest memory alone stands behind
// the solver: no world, no level and no character of the game, so this proves the machinery and not
// the offsets.
#include "boot/game_feet.h"
#include "dfs_check.h"
#include "ee/guest.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <vector>

namespace {
using U = uint32_t;
using Vec = std::array<float, 3>;
namespace feet = dfs::feet;

constexpr U kCharacter = 0x100000, kProp = 0x110000, kObject = 0x111000, kMatrices = 0x112000;
constexpr U kModel = 0x120000, kBones = 0x130000, kGun = 0x140000, kOtherGun = 0x141000;
constexpr U kPartBytes = 80, kMatrixBytes = 64, kRowBytes = 16, kOriginRow = 3;
constexpr float kYaw = 30.0f, kClose = 2e-3f, kRadians = 3.14159265f / 180.0f;

/** One part of the made up person: its links and where its bone stands. */
struct Part {
    int8_t child, next;
    Vec place;
};
// hips, chest, head, then a right and a left arm of three bones each. A part has its own matrix.
constexpr Part kPerson[] = {
    {1, -1, {0, 1.0f, 0}},     {2, -1, {0, 1.3f, 0}},          {-1, 3, {0, 1.6f, 0}},
    {4, 6, {-0.2f, 1.45f, 0}}, {5, -1, {-0.25f, 1.2f, 0.05f}}, {-1, -1, {-0.2f, 1.25f, 0.3f}},
    {7, -1, {0.2f, 1.45f, 0}}, {8, -1, {0.2f, 1.2f, 0.15f}},   {-1, -1, {-0.1f, 1.27f, 0.5f}},
};
constexpr U kParts = std::size(kPerson);
constexpr U kHips = 0, kHead = 2, kShoulder = 3, kElbow = 4, kHand = 5;
constexpr U kLeftShoulder = 6, kLeftElbow = 7, kLeftHand = 8;

template <class T> void put(U at, T value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}

/** Puts a gun prop into a hand. */
void hold(U at, U matrix, int32_t type) {
    put(at + 8, type);
    put(at + 188, kObject);
    put(at + 192, matrix);
    put(at + 196, int32_t{1});
}

/** Lays the character into guest memory: a gun of type 1 in the right hand, on its aim. */
void lay_out() {
    std::memset(g_ram + kCharacter, 0, kOtherGun + 0x1000 - kCharacter);
    put(kProp + 32, kObject);
    put(kProp + 80, kYaw);
    put(kProp + 352, kCharacter);
    put(kObject, kModel);
    put(kObject + 4, kMatrices);
    put(kObject + 92, kBones);
    put(kBones + 20, int32_t{kHead});
    put(kBones + 24, int32_t{kLeftHand});
    put(kModel, kParts);
    for (U i = 0; i < kParts; ++i) {
        put(kModel - kParts * kPartBytes + i * kPartBytes,
            std::array<int8_t, 5>{0, static_cast<int8_t>(i), -1, kPerson[i].child,
                                  kPerson[i].next});
    }
    put(kCharacter + 440, kGun);
    hold(kGun, kHand, 1);
}

/** The character aims this far right of where it stands, and this far up, in degrees. */
void aim(float right, float up) {
    put(kCharacter + 2972, kYaw + right);
    put(kCharacter + 2968, up);
}

/** What the guest does in each frame: it rebuilds every matrix and tells the listener. */
std::vector<uint8_t> animate() {
    for (U i = 0; i < kParts; ++i) {
        const Vec &p = kPerson[i].place;
        const std::array<float, 16> m = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, p[0], p[1], p[2], 1};
        put(kMatrices + i * kMatrixBytes, m);
    }
    if (const auto posed = game_body_hooks().posed) {
        posed(kObject, kProp);
    }
    const uint8_t *first = g_ram + kMatrices;
    return {first, first + size_t{kParts} * kMatrixBytes};
}

/** The bytes the animation alone gives. */
std::vector<uint8_t> untouched() {
    feet::stop();
    auto bytes = animate();
    feet::start();
    return bytes;
}

Vec row(U bone, U which) {
    Vec value;
    std::memcpy(&value, g_ram + kMatrices + bone * kMatrixBytes + which * kRowBytes, sizeof value);
    return value;
}
Vec origin(U bone) {
    return row(bone, kOriginRow);
}
Vec minus(const Vec &a, const Vec &b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
float dot(const Vec &a, const Vec &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
float distance(const Vec &a, const Vec &b) {
    const Vec d = minus(a, b);
    return std::sqrt(dot(d, d));
}
/** The aim in the space of the character. */
Vec wanted(float right, float up) {
    return {std::sin(right * kRadians) * std::cos(up * kRadians), std::sin(up * kRadians),
            std::cos(right * kRadians) * std::cos(up * kRadians)};
}
/** How a place lies as a hand sees it. */
Vec seen_by(U hand, const Vec &place) {
    const Vec to = minus(place, origin(hand));
    return {dot(to, row(hand, 0)), dot(to, row(hand, 1)), dot(to, row(hand, 2))};
}

void a_gun_on_its_aim_keeps_every_byte() {
    lay_out();
    aim(0, 0);
    CHECK(animate() == untouched());
}

void a_barrel_turns_to_the_aim() {
    lay_out();
    aim(10, 5);
    (void)animate();
    CHECK(distance(row(kHand, 2), wanted(10, 5)) < kClose);
}

void a_turned_arm_keeps_its_bones() {
    lay_out();
    (void)untouched();
    const float upper = distance(origin(kShoulder), origin(kElbow)),
                lower = distance(origin(kElbow), origin(kHand));
    const Vec shoulder = origin(kShoulder), hips = origin(kHips);
    aim(10, 5);
    (void)animate();
    CHECK(std::fabs(distance(origin(kShoulder), origin(kElbow)) - upper) < kClose);
    CHECK(std::fabs(distance(origin(kElbow), origin(kHand)) - lower) < kClose);
    CHECK(distance(origin(kShoulder), shoulder) < kClose && origin(kHips) == hips);
}

void the_head_looks_along_the_aim() {
    lay_out();
    aim(10, 5);
    (void)animate();
    CHECK(distance(row(kHead, 2), wanted(10, 5)) < kClose);
}

void a_free_left_hand_stays_on_the_gun() {
    lay_out();
    (void)untouched();
    const Vec grip = seen_by(kHand, origin(kLeftHand)), before = origin(kLeftHand);
    const float upper = distance(origin(kLeftShoulder), origin(kLeftElbow));
    aim(10, 5);
    (void)animate();
    CHECK(distance(origin(kLeftHand), before) > kClose);
    CHECK(distance(seen_by(kHand, origin(kLeftHand)), grip) < kClose);
    CHECK(distance(row(kLeftHand, 2), row(kHand, 2)) < kClose);
    CHECK(std::fabs(distance(origin(kLeftShoulder), origin(kLeftElbow)) - upper) < kClose);
}

void a_left_hand_away_from_the_gun_is_left_alone() {
    lay_out();
    put(kBones + 24, int32_t{kHips}); // no hand hangs there
    (void)untouched();
    const Vec before = origin(kLeftHand);
    aim(10, 0);
    (void)animate();
    CHECK(origin(kLeftHand) == before);
}

void a_lowered_gun_is_left_alone() {
    lay_out();
    aim(60, 0);
    CHECK(animate() == untouched());
}

void a_gun_halfway_off_turns_part_of_the_way() {
    lay_out();
    aim(30, 0);
    (void)animate();
    const float turned = std::atan2(row(kHand, 2)[0], row(kHand, 2)[2]) / kRadians;
    CHECK(turned > 5 && turned < 25);
}

/** A barrel that a grip lays along another axis of the hand follows the aim too. */
void a_grip_type_names_its_barrel() {
    lay_out();
    hold(kGun, kHand, 16);
    aim(100, 0);
    (void)animate();
    CHECK(distance(row(kHand, 0), wanted(100, 0)) < kClose);
    hold(kGun, kHand, 64);
    aim(0, -80);
    (void)animate();
    CHECK(distance(minus({0, 0, 0}, row(kHand, 1)), wanted(0, -80)) < kClose);
}

void a_second_gun_turns_the_left_arm() {
    lay_out();
    put(kCharacter + 332, kOtherGun);
    hold(kOtherGun, kLeftHand, 1);
    aim(10, 0);
    (void)animate();
    CHECK(distance(row(kLeftHand, 2), wanted(10, 0)) < kClose);
    CHECK(distance(row(kHand, 2), wanted(10, 0)) < kClose);
}

/** No gun, a dead character, a gun of another object or of a type without a grip: no byte moves. */
void without_a_held_gun_nothing_moves() {
    const auto unmoved = [](U at, U value) {
        lay_out();
        aim(10, 0);
        put(at, value);
        CHECK(animate() == untouched());
    };
    unmoved(kCharacter + 440, 0);
    unmoved(kCharacter + 0xa9c, 16);
    unmoved(kGun + 188, kObject + 0x100);
    unmoved(kGun + 8, 8);
    unmoved(kProp + 352, 0);
}

/** A replay reads the same guest memory and writes the same bytes, whatever came before. */
void a_replayed_pose_gets_equal_bytes() {
    lay_out();
    aim(10, 5);
    const auto first = animate();
    aim(-15, 0);
    CHECK(animate() != first);
    aim(10, 5);
    CHECK(animate() == first);
    feet::stop();
    feet::start();
    CHECK(animate() == first);
}

void off_no_byte_changes() {
    lay_out();
    aim(10, 5);
    const auto animated = untouched();
    feet::stop();
    CHECK(animate() == animated);
    feet::start();
}
} // namespace

int main() {
    test_begin();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    g_ram = ram.data();
    feet::start();
    a_gun_on_its_aim_keeps_every_byte();
    a_barrel_turns_to_the_aim();
    a_turned_arm_keeps_its_bones();
    the_head_looks_along_the_aim();
    a_free_left_hand_stays_on_the_gun();
    a_left_hand_away_from_the_gun_is_left_alone();
    a_lowered_gun_is_left_alone();
    a_gun_halfway_off_turns_part_of_the_way();
    a_grip_type_names_its_barrel();
    a_second_gun_turns_the_left_arm();
    without_a_held_gun_nothing_moves();
    a_replayed_pose_gets_equal_bytes();
    off_no_byte_changes();
    feet::stop();
    g_ram = nullptr;
    return test_finish();
}
