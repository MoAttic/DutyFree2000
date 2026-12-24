// SPDX-License-Identifier: GPL-3.0-or-later
// Ragdolls over a made up character. Its parts, matrices, object and prop lie in guest memory the
// way the game lays them out. No character of the game is read here, so this proves the machinery
// and not the offsets.
#include "boot/game_bodies.h"
#include "ee/guest.h"
#include "fakes/fake_diagnostics.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
using U = uint32_t;
namespace bodies = dfs::bodies;

constexpr U kCharacter = 0x100000, kProp = 0x110000, kObject = 0x111000, kMatrices = 0x112000;
constexpr U kModel = 0x120000, kState = kCharacter + 0xa9c;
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

template <class T> void put(U at, T value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}
template <class T> T get(U at) {
    T value;
    std::memcpy(&value, g_ram + at, sizeof value);
    return value;
}

/** Lays the character into guest memory, alive. */
void lay_out() {
    std::memset(g_ram + kCharacter, 0, 0x30000);
    put(kCharacter + 3020, kProp);
    put(kState, U{0});
    put(kProp + 32, kObject);
    put(kProp + 48, std::array<float, 3>{10.0f, kFloor, -4.0f});
    put(kProp + 80, kTurn);
    put(kObject, kModel);
    put(kObject + 4, kMatrices);
    put(kModel, kParts);
    put(kModel + 4, kParts);
    for (U i = 0; i < kParts; ++i) {
        const Part &p = kPerson[i];
        const U at = kModel - kParts * 80 + i * 80;
        put(at, std::array<int8_t, 5>{p.type, p.matrix, p.parent, p.child, p.next});
    }
}

/** What the guest does in each frame: it rebuilds every matrix from the animation, which here walks
 *  forward at a speed, and then the game tells the listener. */
void animate(float forward) {
    for (U i = 0; i < kParts; ++i) {
        const auto &p = kPerson[i].place;
        const std::array<float, 16> m = {
            1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, p[0], p[1], p[2] + forward, 1};
        put(kMatrices + i * 64, m);
    }
    if (const auto posed = game_body_hooks().posed) {
        posed(kObject, kProp);
    }
}

std::array<float, 3> origin(U part) {
    return get<std::array<float, 3>>(kMatrices + part * 64 + 48);
}
float distance(U a, U b) {
    const auto p = origin(a), q = origin(b);
    return std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) +
                     (p[2] - q[2]) * (p[2] - q[2]));
}

constexpr MoTechTickRate kRate = {60000, 1001 * MOTECH_NS_PER_SECOND};

void kill() {
    game_body_hooks().killed(0, kCharacter);
    put(kState, U{16});
}

void off_changes_nothing() {
    lay_out();
    const std::vector<uint8_t> before(g_ram + kCharacter, g_ram + kCharacter + 0x30000);
    assert(!game_body_hooks().posed && !game_body_hooks().killed);
    animate(0);
    bodies::step();
    std::vector<uint8_t> after(g_ram + kCharacter, g_ram + kCharacter + 0x30000);
    std::memcpy(after.data() + (kMatrices - kCharacter), before.data() + (kMatrices - kCharacter),
                kParts * 64);
    assert(before == after && bodies::count() == 0);
}

void a_living_character_keeps_its_pose() {
    lay_out();
    bodies::start(kRate);
    for (int i = 0; i < 10; ++i) {
        animate(0.02f * float(i));
        for (U part = 0; part < kParts; ++part) {
            assert(origin(part)[1] == kPerson[part].place[1]);
        }
        bodies::step();
    }
    bodies::stop();
}

/** A killed character falls onto its floor, holds together, keeps the skin with its bones and lies
 *  still in the end. */
void a_kill_falls_and_rests() {
    lay_out();
    bodies::start(kRate);
    for (int i = 0; i < 3; ++i) {
        animate(0.03f * float(i));
        bodies::step();
    }
    kill();
    assert(bodies::count() == 1);
    animate(0.09f);
    // The first pose is where the animation stood.
    assert(std::fabs(origin(0)[1] - 1.0f) < 0.02f && std::fabs(origin(0)[2] - 0.06f) < 0.03f);
    constexpr std::array<std::array<U, 2>, 7> joined = {
        {{0, 2}, {2, 3}, {2, 4}, {4, 5}, {0, 6}, {6, 7}, {2, 8}}};
    float worst_stretch = 0, fastest = 0;
    auto last = origin(0);
    for (int tick = 0; tick < 300; ++tick) {
        bodies::step();
        animate(0.09f);
        for (const auto &[a, b] : joined) {
            const auto &p = kPerson[a].place, &q = kPerson[b].place;
            const float rest = std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]);
            worst_stretch = std::max(worst_stretch, std::fabs(distance(a, b) - rest));
        }
        for (U part = 0; part < kParts; ++part) {
            for (const float f : origin(part)) {
                assert(std::isfinite(f));
            }
            assert(origin(part)[1] > -0.2f); // the floor holds
        }
        const auto now = origin(0);
        fastest = std::max(
            fastest, std::hypot(now[0] - last[0], now[1] - last[1], now[2] - last[2]) * 60.0f);
        last = now;
    }
    // The skin still hangs where the hips and the chest are.
    const float skin = std::min(distance(1, 0), distance(1, 2));
    std::printf("bodies: hips fell from 1.00 to %.2f m, joints gave %.3f m, fastest %.1f m/s, skin "
                "%.2f m\n",
                double(origin(0)[1]), double(worst_stretch), double(fastest), double(skin));
    assert(origin(0)[1] < 0.5f && origin(3)[1] < 0.6f);
    assert(worst_stretch < 0.05f && fastest < 12.0f && skin < 0.35f);
    const auto settled = origin(0);
    for (int tick = 0; tick < 60; ++tick) {
        bodies::step();
    }
    animate(0.09f);
    assert(std::hypot(origin(0)[0] - settled[0], origin(0)[1] - settled[1],
                      origin(0)[2] - settled[2]) < 0.05f);
    // The game gives the character a new life.
    put(kState, U{0});
    bodies::step();
    assert(bodies::count() == 0);
    animate(0);
    assert(origin(0)[1] == 1.0f);
    bodies::stop();
}

std::vector<uint8_t> save() {
    std::vector<uint8_t> bytes(2u << 20);
    dfs::guest::StateIo io(dfs::guest::StateIo::Direction::Save, bytes);
    bodies::walk(io);
    assert(io.ok());
    bytes.resize(io.used());
    return bytes;
}
void load(std::vector<uint8_t> bytes) {
    dfs::guest::StateIo io(dfs::guest::StateIo::Direction::Load, bytes);
    bodies::walk(io);
    assert(io.ok() && io.used() == bytes.size());
}

/** Going back to before the kill and running it again ends on the same bytes. */
void a_death_replays() {
    lay_out();
    bodies::start(kRate);
    const auto run = [] {
        for (int i = 0; i < 90; ++i) {
            if (i == 5) {
                kill();
            }
            animate(0.01f * float(std::min(i, 5)));
            bodies::step();
        }
        return save();
    };
    animate(0);
    bodies::step();
    const auto start = save();
    const auto first = run();
    assert(bodies::count() == 1);
    load(start);
    assert(bodies::count() == 0);
    put(kState, U{0});
    const auto second = run();
    assert(first == second && first != start);
    std::printf("bodies: a replayed death gives the same %zu bytes\n", first.size());
    bodies::stop();
}

/** More dead than the world holds: the oldest gives way and nothing fails. */
void many_die() {
    lay_out();
    bodies::start(kRate);
    for (U i = 0; i < bodies::kMaxBodies + 3; ++i) {
        // Every character is a copy with its own address and the same object and model.
        const U other = kCharacter + 0x40000 + i * 0x2000;
        std::memset(g_ram + other, 0, 0x2000);
        put(other + 3020, kProp);
        put(other + 0xa9c, U{16});
        animate(0);
        if (i == 0) {
            bodies::step();
        }
        game_body_hooks().killed(0, other);
    }
    assert(bodies::count() == bodies::kMaxBodies);
    for (int i = 0; i < 30; ++i) {
        bodies::step();
    }
    assert(bodies::count() == bodies::kMaxBodies);
    bodies::stop();
}

/** Broken links, addresses outside memory and numbers that are none leave the guest alone. */
void a_broken_character_is_left_alone() {
    const auto dies_as_before = [](auto &&harm) {
        lay_out();
        bodies::start(kRate);
        harm();
        animate(0);
        bodies::step();
        game_body_hooks().killed(0, kCharacter);
        assert(bodies::count() == 0);
        bodies::stop();
    };
    const U first = kModel - kParts * 80;
    dies_as_before([&] { put(first + 5 * 80 + 3, int8_t{0}); }); // a circle of parts
    dies_as_before([&] { put(first + 3, int8_t{100}); });        // a part that is none
    dies_as_before([] { put(kModel, U{0}); });
    dies_as_before([] { put(kModel, U{0x7FFFFFFF}); });
    dies_as_before([] { put(kObject, U{0x1FFFFFFC}); });
    dies_as_before([] { put(kProp + 80, std::nanf("")); });
    lay_out();
    bodies::start(kRate);
    game_body_hooks().killed(0, 0);          // nobody
    game_body_hooks().killed(0, 0x1FFFFFF0); // outside memory
    game_body_hooks().killed(0, kCharacter); // never drawn, so it has no pose
    assert(bodies::count() == 0);
    bodies::stop();
}
} // namespace

int main() {
    dfs::sys::fake_diagnostics().headless = true;
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    g_ram = ram.data();
    off_changes_nothing();
    a_living_character_keeps_its_pose();
    a_kill_falls_and_rests();
    a_death_replays();
    many_die();
    a_broken_character_is_left_alone();
    g_ram = nullptr;
    std::printf("bodies: every check passed\n");
    return 0;
}
