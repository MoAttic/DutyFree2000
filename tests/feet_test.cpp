// SPDX-License-Identifier: GPL-3.0-or-later
// The Animation plugin and the limbs it keeps above the floor, over a made up character. No
// character of the game is read here, so this proves the machinery and not the offsets.
#include "boot/game_feet.h"
#include "dfs_check.h"
#include "ee/guest.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include <motech/conformance.h>
}

namespace {
using U = uint32_t;
namespace feet = dfs::feet;

constexpr U kProp = 0x110000, kObject = 0x111000, kMatrices = 0x112000, kModel = 0x120000;
constexpr U kPartBytes = 80, kMatrixBytes = 64, kOrigin = 48;
constexpr float kClose = 2e-3f;

/** One part of the made up person: its type, its links and where its bone stands. */
struct Part {
    int8_t type, matrix, parent, child, next;
    std::array<float, 3> place;
};
// hips, a bent left leg whose shin carries a skin, and a straight right leg
constexpr Part kPerson[] = {
    {0, 0, -1, 1, -1, {0, 0.9f, 0}},        {0, 1, 0, 2, 5, {0.1f, 0.85f, 0}},
    {0, 2, 1, 3, -1, {0.1f, 0.45f, 0.1f}},  {0, 3, 2, -1, 4, {0.1f, 0.05f, 0}},
    {2, 4, 2, -1, -1, {0.1f, 0.3f, 0.05f}}, {0, 5, 0, 6, -1, {-0.1f, 0.85f, 0}},
    {0, 6, 5, 7, -1, {-0.1f, 0.45f, 0}},    {0, 7, 6, -1, -1, {-0.1f, 0.05f, 0}},
};
constexpr U kParts = std::size(kPerson);
constexpr U kHips = 0, kThigh = 1, kShin = 2, kFoot = 3, kSkin = 4;
constexpr U kOtherThigh = 5, kOtherShin = 6, kOtherFoot = 7;

template <class T> void put(U at, T value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}

/** Lays the character into guest memory. */
void lay_out() {
    put(kProp + 32, kObject);
    put(kObject, kModel);
    put(kObject + 4, kMatrices);
    put(kModel, kParts);
    for (U i = 0; i < kParts; ++i) {
        const Part &p = kPerson[i];
        put(kModel - kParts * kPartBytes + i * kPartBytes,
            std::array<int8_t, 5>{p.type, p.matrix, p.parent, p.child, p.next});
    }
}

/** What the guest does in each frame: it rebuilds every matrix, here at a height, and tells the
 *  listener. */
void animate(float height) {
    for (U i = 0; i < kParts; ++i) {
        const auto &p = kPerson[i].place;
        const std::array<float, 16> m = {1,    0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, p[0], p[1] + height,
                                         p[2], 1};
        put(kMatrices + i * kMatrixBytes, m);
    }
    if (const auto posed = game_body_hooks().posed) {
        posed(kObject, kProp);
    }
}

std::array<float, 3> origin(U part) {
    std::array<float, 3> value;
    std::memcpy(&value, g_ram + kMatrices + part * kMatrixBytes + kOrigin, sizeof value);
    return value;
}
float distance(const std::array<float, 3> &a, const std::array<float, 3> &b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}
bool near(float a, float b) {
    return std::fabs(a - b) < kClose;
}
std::vector<uint8_t> matrices() {
    const uint8_t *first = g_ram + kMatrices;
    return {first, first + size_t{kParts} * kMatrixBytes};
}
/** The matrices the animation alone gives at a height. */
std::vector<uint8_t> untouched(float height) {
    const GameBodyHooks hooks = game_body_hooks();
    game_set_body_hooks({});
    animate(height);
    game_set_body_hooks(hooks);
    return matrices();
}

void the_plugin_keeps_the_contract() {
    const MoTechAnimationApi &api = feet::plugin();
    CHECK(motech_animation_api_check(&api) == MOTECH_OK);
    CHECK((api.capabilities & MOTECH_ANIMATION_CAP_IK) != 0);
    CHECK((api.capabilities & MOTECH_ANIMATION_CAP_EQUAL_BITS) != 0);
    MoTechConformance report;
    motech_conformance_init(&report, nullptr, nullptr);
    CHECK(motech_conformance_animation(&report, &api) == MOTECH_OK);
    CHECK(report.failed == 0 && report.passed > 0);
}

/** A foot on the floor or above it leaves every byte alone. */
void a_standing_character_is_left_alone() {
    for (const float height : {0.0f, 0.4f, -0.05f}) {
        const auto before = untouched(height);
        animate(height);
        CHECK(matrices() == before);
    }
}

/** A character that sank bends both knees. The bones keep their lengths and nothing above moves. */
void sunk_feet_stand_on_the_floor() {
    constexpr float kDrop = -0.15f;
    (void)untouched(kDrop);
    const auto hips = origin(kHips), thigh = origin(kThigh), other = origin(kOtherThigh);
    const float upper = distance(thigh, origin(kShin)),
                lower = distance(origin(kShin), origin(kFoot));
    const float skin = distance(origin(kShin), origin(kSkin));
    animate(kDrop);
    CHECK(near(origin(kFoot)[1], 0) && near(origin(kOtherFoot)[1], 0));
    CHECK(near(origin(kFoot)[0], 0.1f) && near(origin(kFoot)[2], 0));
    CHECK(origin(kHips) == hips);
    CHECK(distance(origin(kThigh), thigh) < kClose &&
          distance(origin(kOtherThigh), other) < kClose);
    CHECK(near(distance(origin(kThigh), origin(kShin)), upper));
    CHECK(near(distance(origin(kShin), origin(kFoot)), lower));
    CHECK(near(distance(origin(kShin), origin(kSkin)), skin));
    // Both knees point forward, the straight one as well.
    CHECK(origin(kShin)[2] > 0.1f && origin(kOtherShin)[2] > 0.1f);
    std::printf("feet: knees at %.2f and %.2f m\n", double(origin(kShin)[2]),
                double(origin(kOtherShin)[2]));
}

/** The same pose gives the same bytes, whatever was solved before. */
void a_pose_repeats() {
    animate(-0.15f);
    const auto first = matrices();
    animate(-0.3f);
    CHECK(matrices() != first);
    animate(-0.15f);
    CHECK(matrices() == first);
    feet::stop();
    feet::start();
    animate(-0.15f);
    CHECK(matrices() == first);
}

int g_heard = 0;
/** The listener that was there first still hears every pose and gets it back in the end. */
void the_other_listener_stays() {
    feet::stop();
    const auto listen = [](U, U) { ++g_heard; };
    game_set_body_hooks({nullptr, listen});
    feet::start();
    animate(0);
    CHECK(g_heard == 1);
    feet::stop();
    animate(-0.15f);
    CHECK(g_heard == 2 && matrices() == untouched(-0.15f));
    game_set_body_hooks({});
}

/** Broken links and addresses outside memory change nothing. */
void a_broken_character_is_left_alone() {
    feet::start();
    const U first = kModel - kParts * kPartBytes;
    put(first + kFoot * kPartBytes + 3, int8_t{0}); // a circle of parts
    const auto before = untouched(-0.15f);
    animate(-0.15f);
    CHECK(matrices() == before);
    put(kObject, U{0x1FFFFFFC});
    animate(-0.15f);
    CHECK(matrices() == before);
    feet::stop();
}
} // namespace

int main() {
    test_begin();
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    g_ram = ram.data();
    lay_out();
    the_plugin_keeps_the_contract();
    CHECK(!game_body_hooks().posed);
    feet::start();
    a_standing_character_is_left_alone();
    sunk_feet_stand_on_the_floor();
    a_pose_repeats();
    the_other_listener_stays();
    a_broken_character_is_left_alone();
    CHECK(!game_body_hooks().posed);
    g_ram = nullptr;
    return test_finish();
}
