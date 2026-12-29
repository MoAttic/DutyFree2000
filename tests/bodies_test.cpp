// SPDX-License-Identifier: GPL-3.0-or-later
// Ragdolls over a made up character. Its parts, matrices, object and prop lie in guest memory the
// way the game lays them out. No character of the game is read here, so this proves the machinery
// and not the offsets.
#include "boot/game_bodies.h"
#include "boot/game_impulse.h"
#include "boot/game_sim.h"
#include "committed_files.h"
#include "dfs_check.h"
#include "fakes/captured_log.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/ragdoll_person.h"
#include "g_promote.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include "qcommon/com_engine.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

// The function table of the program, which the runtime and the promotions read. It covers the text
// of the guest where animUpdate and calMatrices stand.
constexpr uint32_t kTextBase = 0x200000, kTextEnd = 0x300000;
const uint32_t g_ps2RecompiledFunctionTableBase = kTextBase;
const uint32_t g_ps2RecompiledFunctionTableEnd = kTextEnd;
const uint32_t g_ps2RecompiledFunctionTableSlotCount = (kTextEnd - kTextBase) / 4;
game_native_fn g_ps2RecompiledFunctionTable[(kTextEnd - kTextBase) / 4]{};

namespace {
namespace bodies = dfs::bodies;
using namespace dfs::test::person;

float distance(U a, U b) {
    const auto p = origin(a), q = origin(b);
    return std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) +
                     (p[2] - q[2]) * (p[2] - q[2]));
}

constexpr MoTechTickRate kRate = {60000, 1001 * MOTECH_NS_PER_SECOND};

/** Runs a death up to and through its release, while the clip walks towards the pose of the
 * release, which stands two paces forward. */
void follow_clip(float pace = 0, U offset = 0) {
    bodies::step();
    for (int tick = 1; tick <= kClipTicks; ++tick) {
        animate(pace * float(2 + tick - kClipTicks), offset);
        bodies::step();
    }
}

/** Lets the person walk forward, this far in each tick, kills it and follows its clip to the
 *  release. */
void walk_and_die(float pace, U offset = 0) {
    for (int i = 0; i < 3; ++i) {
        animate(pace * float(i - kClipTicks), offset);
        bodies::step();
    }
    kill(offset);
    follow_clip(pace, offset);
}

/** How far two parts of one person stand apart. */
float distance_of(U a, U b, U offset) {
    const auto p = origin(a, offset), q = origin(b, offset);
    return std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) +
                     (p[2] - q[2]) * (p[2] - q[2]));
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
    walk_and_die(0.03f);
    assert(bodies::count() == 1);
    animate(0.09f);
    // The first pose goes on from where the clip stood.
    assert(std::fabs(origin(0)[1] - 1.0f) < 0.02f && std::fabs(origin(0)[2] - 0.09f) < 0.03f);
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

/** A clip that leaps: how high it has every bone, this many ticks after the death. */
float leap(int tick) {
    return 0.08f * float(tick) - 0.002f * float(tick * tick);
}

/** A dying body stands where its clip has it, in the air too, until the release. Its ragdoll goes
 * on from there with the motion of the clip. A victim that lives again before that never falls. */
void a_death_follows_its_clip_into_the_air() {
    lay_out();
    bodies::start(kRate);
    for (int i = -2; i <= 0; ++i) {
        animate(0.02f * float(i));
        bodies::step();
    }
    kill();
    for (int tick = 1; tick <= kClipTicks; ++tick) {
        bodies::step();
        animate(0.02f * float(tick), 0, leap(tick));
        assert(bodies::count() == 0 && bodies::moves(kObject));
        for (U part = 0; part < kParts; ++part) {
            assert(origin(part)[1] == kPerson[part].place[1] + leap(tick));
            assert(origin(part)[2] == kPerson[part].place[2] + 0.02f * float(tick));
        }
    }
    bodies::step();
    assert(bodies::count() == 1);
    animate(0.02f * float(kClipTicks + 1), 0, leap(kClipTicks + 1));
    const auto released = origin(0);
    assert(released[1] > 1.6f && std::fabs(released[1] - 1.0f - leap(kClipTicks)) < 0.06f);
    assert(std::fabs(released[2] - 0.02f * float(kClipTicks + 1)) < 0.03f);
    for (int tick = 0; tick < 300; ++tick) {
        bodies::step();
        animate(0.5f);
    }
    std::printf("bodies: released at %.2f m up, the hips came to rest at %.2f m\n",
                double(released[1]), double(origin(0)[1]));
    assert(origin(0)[1] < 0.5f);
    put(kState, U{0});
    bodies::step();
    animate(0);
    kill();
    bodies::step();
    put(kState, U{0});
    follow_clip();
    assert(bodies::count() == 0 && !bodies::moves(kObject));
    bodies::stop();
}

std::vector<uint8_t> save() {
    std::vector<uint8_t> bytes(8u << 20);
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

/** Kills three more characters than the world holds. */
void kill_a_crowd() {
    for (U i = 0; i < bodies::kMaxBodies + 3; ++i) {
        // Every character is a copy with its own address and the same object and model.
        const U other = kCharacter + 0x40000 + i * 0x2000;
        std::memset(g_ram + other, 0, 0x2000);
        put(other + 3020, kProp);
        put(other + 0xa9c, kDead);
        animate(0);
        if (i == 0) {
            bodies::step();
        }
        game_body_hooks().killed(0, other, {});
    }
}

int no_step(MoTechPhysicsWorld *) {
    return MOTECH_OK;
}

/** Releases the crowd without a step of the physics, since a heap of them does not fit the budget.
 */
void release_the_crowd() {
    // The plugin owns a writable table and hands it out as a constant one.
    auto &api = const_cast<MoTechPhysicsApi &>(bodies::plugin());
    const auto step = api.step;
    api.step = no_step;
    follow_clip();
    api.step = step;
}

/** More dead than the world holds: the oldest gives way and nothing fails. */
void many_die() {
    lay_out();
    bodies::start(kRate);
    kill_a_crowd();
    release_the_crowd();
    assert(bodies::count() == bodies::kMaxBodies);
    bodies::stop();
}

/** How far past the first person the people of a full world stand. */
constexpr U kFarPeople = 0x900000;

/** A world with every ragdoll it holds still steps. The dead stand apart here, each with a prop and
 *  an object of its own, since a heap of them does not fit the budget. */
void a_full_world_steps() {
    bodies::start(kRate);
    for (U i = 0; i < bodies::kMaxBodies; ++i) {
        // Past the globals of the guest and the records of the level.
        const U at = kFarPeople + i * kPersonBytes;
        lay_out(at);
        put(kProp + at + 48, std::array<float, 3>{-35.0f + 4.0f * float(i % 16), kFloor,
                                                  -40.0f + 4.0f * float(i / 16)});
        // Two frames at the spot, so the ragdoll starts at rest.
        animate(0, at);
        animate(0, at);
        kill(at);
    }
    for (int tick = 0; tick <= kClipTicks; ++tick) {
        for (U i = 0; i < bodies::kMaxBodies; ++i) {
            animate(0, kFarPeople + i * kPersonBytes);
        }
        bodies::step();
    }
    assert(bodies::count() == bodies::kMaxBodies);
    bodies::stop();
}

/** A full world still saves. */
void a_full_heap_saves() {
    lay_out();
    bodies::start(kRate);
    kill_a_crowd();
    release_the_crowd();
    assert(!save().empty() && bodies::count() == bodies::kMaxBodies);
    bodies::stop();
}

/** The pose of one frame of a death: the whole body tumbles about the hips and flies, the chest
 *  bends and both legs kick apart. Bones keep their lengths. */
struct Throw {
    float tumble = 0, bend = 0, kick = 0, fly = 0;
};
using Point = std::array<float, 3>;
/** A rigid motion for row vectors: the three axes and the origin. */
struct Motion {
    std::array<Point, 3> axis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    Point origin{};
};
Point carried(const Motion &m, const Point &p) {
    Point out = m.origin;
    for (size_t i = 0; i < 3; ++i) {
        for (size_t k = 0; k < 3; ++k) {
            out[k] += p[i] * m.axis[i][k];
        }
    }
    return out;
}
/** Turns about an axis through a pivot and then applies an outer motion. */
Motion turned(const Motion &outer, size_t about, float angle, const Point &pivot) {
    const size_t a = (about + 1) % 3, b = (about + 2) % 3;
    Motion turn;
    turn.axis[a][a] = turn.axis[b][b] = std::cos(angle);
    turn.axis[a][b] = std::sin(angle);
    turn.axis[b][a] = -std::sin(angle);
    const Point swung = carried(turn, pivot);
    for (size_t k = 0; k < 3; ++k) {
        turn.origin[k] = pivot[k] - swung[k];
    }
    Motion out;
    out.origin = carried(outer, turn.origin);
    for (size_t i = 0; i < 3; ++i) {
        const Point tip = carried(outer, turn.axis[i]);
        for (size_t k = 0; k < 3; ++k) {
            out.axis[i][k] = tip[k] - outer.origin[k];
        }
    }
    return out;
}
/** Rebuilds the matrices of a thrown pose as the guest does, where a skin join is a copy of the
 *  bone below it, and tells the listener. A stale join is left as the last frame wrote it. */
void throw_pose(const Throw &t, bool stale_join = false) {
    Motion body = turned(Motion{}, 0, t.tumble, kPerson[0].place);
    body.origin[2] += t.fly;
    const Motion chest = turned(body, 2, t.bend, kPerson[2].place);
    const Motion left = turned(body, 2, t.kick, kPerson[6].place);
    const Motion right = turned(body, 2, -t.kick, kPerson[10].place);
    for (U i = 0; i < kParts; ++i) {
        const U bone = i == 1 ? 2 : i;
        // The legs hang on the hips. The chest carries the head and both arms.
        const bool left_leg = bone == 6 || bone == 7;
        const Motion &m = bone >= 10 ? right : left_leg ? left : bone >= 2 ? chest : body;
        const Point at = carried(m, kPerson[bone].place);
        const auto &[x, y, z] = m.axis;
        if (i != 1 || !stale_join) {
            put(kMatrices + i * 64,
                std::array<float, 16>{x[0], x[1], x[2], 0, y[0], y[1], y[2], 0, z[0], z[1], z[2], 0,
                                      at[0], at[1], at[2], 1});
        }
    }
    game_body_hooks().posed(kObject, kProp);
}

/** The farthest a value of the skin join stands from the same value of the chest matrix. */
float join_gap() {
    const auto join = get<std::array<float, 16>>(kMatrices + 64);
    const auto chest = get<std::array<float, 16>>(kMatrices + 2 * 64);
    float worst = 0;
    for (size_t i = 0; i < join.size(); ++i) {
        worst = std::max(worst, std::fabs(join[i] - chest[i]));
    }
    return worst;
}

/** An explosion throws the character in one frame and the death animation flails on while the prop
 *  is carried away. No bone may leave its parent and no skin join may leave its bone. */
bool a_blast_stays_whole(MoTechTickRate rate, bool stale_join) {
    lay_out();
    bodies::start(rate);
    for (int i = 0; i < 3; ++i) {
        throw_pose({});
        bodies::step();
    }
    throw_pose({2.5f, 0.9f, 1.4f, 3.0f});
    bodies::step();
    kill();
    constexpr std::array<std::array<U, 2>, 9> joined = {
        {{0, 2}, {2, 3}, {2, 4}, {4, 5}, {0, 6}, {6, 7}, {2, 8}, {0, 10}, {10, 11}}};
    float worst_stretch = 0, worst_reach = 0, worst_join = 0;
    for (int tick = 0; tick < 400; ++tick) {
        const float wave = std::sin(0.4f * float(tick));
        if (tick < 40) {
            put(kProp + 48, std::array<float, 3>{10.0f + 0.3f * float(tick), kFloor, -4.0f});
        }
        throw_pose({2.5f + wave, wave, 1.4f * wave, 3.0f}, stale_join && tick > 0);
        const bool ragdoll = bodies::count() == 1;
        for (const auto &[a, b] : joined) {
            const auto &p = kPerson[a].place, &q = kPerson[b].place;
            const float rest = std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]);
            worst_stretch = std::max(worst_stretch, std::fabs(distance(a, b) - rest));
        }
        for (U part = 0; part < kParts; ++part) {
            for (const float f : get<std::array<float, 16>>(kMatrices + part * 64)) {
                assert(std::isfinite(f));
            }
            worst_reach = std::max(worst_reach, distance(0, part));
        }
        if (ragdoll) {
            worst_join = std::max(worst_join, stale_join ? distance(1, 2) : join_gap());
        }
        bodies::step();
    }
    std::printf("bodies: blast at %.0f Hz%s, joints gave %.3f m, reach %.2f m, join gap %.3f\n",
                motech_tick_rate_hz(rate), stale_join ? " with a stale join" : "",
                double(worst_stretch), double(worst_reach), double(worst_join));
    bodies::stop();
    return worst_stretch < 0.1f && worst_reach < 1.5f && worst_join < 0.01f;
}

/** Broken links, addresses outside memory and numbers that are none leave the guest alone. */
void a_broken_character_is_left_alone() {
    const auto dies_as_before = [](auto &&harm) {
        lay_out();
        bodies::start(kRate);
        harm();
        animate(0);
        bodies::step();
        game_body_hooks().killed(0, kCharacter, {});
        follow_clip();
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
    game_body_hooks().killed(0, 0, {});          // nobody
    game_body_hooks().killed(0, 0x1FFFFFF0, {}); // outside memory
    game_body_hooks().killed(0, kCharacter, {}); // never drawn, so it has no pose
    assert(bodies::count() == 0);
    bodies::stop();
}

/** A closed part may name the matrix of a bone, as a part of a bot does with a thigh. That matrix
 *  must move once, so the leg keeps its length. */
void a_shared_matrix_moves_once() {
    lay_out();
    const U count = kParts + 1, first = kModel - count * 80;
    for (U i = 0; i < kParts; ++i) {
        const Part &p = kPerson[i];
        // The right thigh, the last part on the hips, gets the closed part as its sibling.
        const int8_t next = i == 10 ? int8_t{12} : p.next;
        put(first + i * 80, std::array<int8_t, 5>{p.type, p.matrix, p.parent, p.child, next});
    }
    put(first + kParts * 80, std::array<int8_t, 5>{3, 6, 0, -1, -1});
    put(kModel, count);
    bodies::start(kRate);
    for (int i = 0; i < 3; ++i) {
        animate(0);
        bodies::step();
    }
    kill();
    float worst = 0;
    for (int tick = 0; tick < 200; ++tick) {
        bodies::step();
        animate(0);
        worst = std::max(worst, std::fabs(distance(0, 6) - std::hypot(0.1f, 0.05f)));
        worst = std::max(worst, std::fabs(distance(6, 7) - 0.45f));
    }
    std::printf("bodies: a shared matrix, the leg gave %.3f m\n", double(worst));
    assert(bodies::count() == 1 && worst < 0.05f);
    bodies::stop();
}

// ---- the guest's animUpdate and calMatrices, run through the native handler
constexpr U kAnimUpdate = 0x212cf8, kCalMatrices = kAnimUpdate + 272;
constexpr U kGlobalPointer = 0x3b47f0, kCurrentPlayer = 0x3afa24, kPlayerCount = 0x3ae764;
constexpr U kFrameStep = 0x3afc58;
constexpr U kPlayer = 0x300000, kViewBit = 0x01000000;
/** How far one field of the running animation carries the made up person, in meters. */
constexpr float kStride = 0.05f;
/** The matrices calMatrices has rebuilt whole. */
int g_whole_poses = 0;

/** Stands in for the guest's calMatrices. A player and a bot that a viewport shows get every
 *  matrix, a step of the running animation on. Another bot gets what the guest leaves there: every
 *  part but the root chained once more onto its old self. */
void cal_matrices(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    const U object = getRegU32(ctx, 4), prop = get<U>(object + 244);
    const bool whole =
        get<U>(get<U>(prop + 352)) < get<U>(kPlayerCount) || (get<U>(prop + 16) & 0x0f000000) != 0;
    const float forward = get<float>(kFrameStep) * kStride;
    g_whole_poses += whole ? 1 : 0;
    for (U i = 0; i < kParts; ++i) {
        const auto &p = kPerson[i].place;
        const float stray = whole ? 0 : 5.0e7f * float(i);
        const std::array<float, 16> m = {
            1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, p[0] + stray, p[1], p[2] + forward, 1};
        put(kMatrices + i * 64, m);
    }
    ctx->pc = getRegU32(ctx, 31);
}

/** Stands in for the guest code of animUpdate, which calls calMatrices for a character. */
void anim_update_body(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    cal_matrices(ram, ctx, runtime);
}

/** Stands in for guest code that the test does not look at: it only returns. */
void return_to_caller(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    ctx->pc = getRegU32(ctx, 31);
}

/** A guest inside one call, with the person laid out as a character. */
struct Guest {
    PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    Guest() {
        runtime.rdram = g_ram;
        ctx.pc = kAnimUpdate;
        ctx.r[28] = _mm_cvtsi32_si128(static_cast<int>(kGlobalPointer));
        ctx.r[29] = _mm_cvtsi32_si128(0x400000);
        ctx.r[31] = _mm_cvtsi32_si128(0x1234);
    }
};

/** Makes the person a character of an index, with one player. */
void cast(U index) {
    put(kObject + 244, kProp);
    put(kProp + 8, U{8});
    put(kProp + 352, kCharacter);
    put(kCharacter, index);
    put(kModel + 4, kParts);
    put(kCurrentPlayer, kPlayer);
    put(kPlayer + 1764, U{1});
    put(kPlayerCount, U{1});
    put(kFrameStep, 1.0f);
}

/** Runs ticks of animUpdate while some viewports show the person, its prop running on. */
void run_ticks(U views, int count) {
    game_set_body_runner(anim_update_body);
    const game_native_fn update = game_promote_lookup(kAnimUpdate);
    assert(update);
    for (int i = 0; i < count; ++i) {
        Guest guest;
        guest.ctx.r[4] = _mm_cvtsi32_si128(static_cast<int>(kObject));
        put(kProp + 16, views);
        auto at = get<std::array<float, 3>>(kProp + 48);
        at[0] += 0.05f;
        put(kProp + 48, at);
        update(g_ram, &guest.ctx, &guest.runtime);
        bodies::step();
    }
}

/** Kills the person with the guest behind the kill, as the game does. */
void kill_in_guest() {
    Guest guest;
    game_body_hooks().killed(0, kCharacter, game_pose(g_ram, &guest.ctx, &guest.runtime));
    put(kState, kDead);
}

/** Looks at the dead person for a while and checks that its bones stay a body on its floor. */
void looked_at_it_is_a_body() {
    for (int i = 0; i < 100; ++i) {
        run_ticks(kViewBit, 1);
        for (U part = 0; part < kParts; ++part) {
            assert(distance(0, part) < 1.5f && origin(part)[1] > -0.2f);
        }
    }
}

/** A bot that no viewport shows is killed and then looked at. Its ragdoll is posed at the kill, and
 *  the guest is left as it was. A shown bot is posed by its frames alone. */
void a_bot_killed_unshown_falls_whole() {
    lay_out();
    assert(game_register_native_promotions("us-2.0"));
    assert(game_promote_address(kCalMatrices, cal_matrices));
    cast(1);
    bodies::start(kRate);
    run_ticks(0, 30);
    const std::vector<uint8_t> before(g_ram + kCharacter, g_ram + kCharacter + 0x30000);
    const int posed = g_whole_poses;
    Guest guest;
    const std::string text = dfs::test::logged([&] {
        game_body_hooks().killed(0, kCharacter, game_pose(g_ram, &guest.ctx, &guest.runtime));
    });
    assert(text.empty() && bodies::count() == 1);
    assert(g_whole_poses == posed + 2);
    assert(before == std::vector<uint8_t>(g_ram + kCharacter, g_ram + kCharacter + 0x30000));
    assert(get<float>(kFrameStep) == 1.0f);
    put(kState, kDead);
    looked_at_it_is_a_body();
    // A bot that a viewport shows has its poses already, so its kill poses nothing more.
    put(kState, U{0});
    bodies::step();
    run_ticks(kViewBit, 3);
    const int frames = g_whole_poses;
    kill_in_guest();
    assert(bodies::count() == 0 && g_whole_poses == frames);
    run_ticks(kViewBit, kClipTicks + 1);
    assert(bodies::count() == 1 && g_whole_poses == frames + kClipTicks + 1);
    looked_at_it_is_a_body();
    bodies::stop();
    game_promote_clear();
}

/** Kills the person and lets the guest keep its pose, a planted fault and all, to the release,
 *  which says what it refuses. */
std::string refused_death() {
    return dfs::test::logged([] {
        game_body_hooks().killed(0, kCharacter, {});
        for (int tick = 0; tick <= kClipTicks; ++tick) {
            bodies::step();
            game_body_hooks().posed(kObject, kProp);
        }
    });
}

/** A bone too far for the engine is named with the check that refuses it. */
void a_bone_out_of_reach_is_named() {
    lay_out();
    bodies::start(kRate);
    animate(0);
    put(kMatrices + 7 * 64 + 48, 5.0e7f); // the left foot
    game_body_hooks().posed(kObject, kProp);
    const std::string text = refused_death();
    assert(text.find("by engine_can_hold, length ") != std::string::npos);
    assert(bodies::count() == 0);
    bodies::stop();
}

/** A bone whose child stands absurdly far has no shape. The log names it, the world stays as it
 *  was, and the next death still falls. */
void a_shapeless_bone_is_refused() {
    lay_out();
    bodies::start(kRate);
    animate(0);
    put(kMatrices + 7 * 64 + 48, 1.0e20f); // the left foot
    game_body_hooks().posed(kObject, kProp);
    const std::string text = refused_death();
    // Bones count child first, so the left leg follows the chest and both arms.
    assert(text.starts_with("bodies: ragdoll refused at bone 7 (bone7) by motech_ragdoll_enter, "
                            "length inf m, previous "));
    // The refused kill took the level in, and a second one adds nothing.
    const size_t before = save().size();
    (void)refused_death();
    assert(bodies::count() == 0 && save().size() == before);
    animate(0);
    animate(0);
    kill();
    follow_clip();
    assert(bodies::count() == 1);
    bodies::step();
    bodies::stop();
}

int refuse_ragdoll(MoTechPhysicsWorld *, const MoTechRagdollDesc *, MoTechRagdollId *) {
    return MOTECH_ERR_INVALID;
}

/** A refusal by the plugin itself leaves no ragdoll and no ground behind. */
void a_refused_creation_is_skipped() {
    lay_out();
    bodies::start(kRate);
    animate(0);
    // The plugin owns a writable table and hands it out as a constant one.
    auto &api = const_cast<MoTechPhysicsApi &>(bodies::plugin());
    const auto create = api.ragdoll_create;
    api.ragdoll_create = refuse_ragdoll;
    const std::string text = refused_death();
    const size_t before = save().size();
    (void)refused_death();
    api.ragdoll_create = create;
    assert(text == "bodies: ragdoll of 11 bones refused by ragdoll_create, every bone passes each "
                   "check\n");
    assert(bodies::count() == 0 && save().size() == before);
    bodies::step();
    bodies::stop();
}

namespace level = dfs::test::level;

/** Where the person stands in the level once it faces along z, so its own axes are the level's. */
constexpr float kAtX = 10.0f, kAtZ = -4.0f;
/** A bone origin may sit this far inside a surface, which is the reach of the contact. */
constexpr float kSink = 0.15f;
/** The level place of a part of a person. */
std::array<float, 3> placed(U part, U offset = 0, float raised = 0) {
    const auto p = origin(part, offset);
    return {p[0] + kAtX, p[1] + kFloor + raised, p[2] + kAtZ};
}
/** Lays a person that faces along z, some way above the floor of the level. */
void stand_facing_z(U offset = 0, float raised = 0) {
    lay_out(offset);
    put(kProp + offset + 80, 0.0f);
    put(kProp + offset + 48, std::array<float, 3>{kAtX, kFloor + raised, kAtZ});
}
/** A body that dies over a ramp lies along the ramp, far below where its character stood. */
void a_body_lies_on_a_slope() {
    constexpr float kRise = 0.3f, kUnder = 2.0f;
    const auto height = [&](float z) { return kUnder + kRise * (z - kAtZ); };
    stand_facing_z();
    level::lay(
        {{{{0, height(-12), -12}, {20, height(-12), -12}, {20, height(4), 4}, {0, height(4), 4}}}});
    bodies::start(kRate);
    walk_and_die(0);
    assert(bodies::count() == 1);
    for (int tick = 0; tick < 300; ++tick) {
        bodies::step();
        animate(0);
        for (U part = 0; part < kParts; ++part) {
            const auto at = placed(part);
            assert(at[1] > height(at[2]) - kSink);
        }
    }
    const auto hips = placed(0);
    std::printf("bodies: on the ramp the hips rest %.2f m above it\n",
                double(hips[1] - height(hips[2])));
    assert(hips[1] - height(hips[2]) < 0.4f);
    bodies::stop();
}

/** A body thrown down a stair goes down its steps and into none of them. */
void a_body_falls_down_stairs() {
    constexpr float kDrop = 0.3f, kDeep = 0.5f, kEdge = -3.8f;
    const auto height = [&](float z) {
        const int step = z < kEdge ? 0 : std::min(3, 1 + int((z - kEdge) / kDeep));
        return kFloor - kDrop * float(step);
    };
    std::vector<level::Floor> treads;
    std::vector<level::Wall> risers;
    treads.push_back(level::flat(5, 15, -8, kEdge, kFloor));
    for (int i = 1; i <= 3; ++i) {
        const float from = kEdge + kDeep * float(i - 1);
        const float to = i == 3 ? 4.0f : from + kDeep;
        const float y = kFloor - kDrop * float(i);
        treads.push_back(level::flat(5, 15, from, to, y));
        risers.push_back({15, from, 5, from, y, y + kDrop}); // faces down the stair
    }
    stand_facing_z();
    level::lay(treads, risers);
    bodies::start(kRate);
    walk_and_die(0.05f);
    assert(bodies::count() == 1);
    float lowest = kFloor;
    for (int tick = 0; tick < 300; ++tick) {
        bodies::step();
        animate(0.1f);
        lowest = kFloor;
        for (U part = 0; part < kParts; ++part) {
            const auto at = placed(part);
            assert(at[1] > height(at[2] + 0.1f) - kSink);
            lowest = std::min(lowest, at[1]);
        }
    }
    std::printf("bodies: down the stair the lowest bone rests at %.2f m\n", double(lowest));
    assert(lowest < kFloor - kDrop);
    bodies::stop();
}

/** A foot that stands just over the floor makes a very short limb, and the ragdoll still starts. */
void a_foot_on_the_floor_still_falls() {
    stand_facing_z();
    // The lowest bones of the person stand half a meter up, so this floor is just under them.
    level::lay({level::flat(-40, 60, -54, 46, kFloor + 0.47f)});
    bodies::start(kRate);
    walk_and_die(0);
    assert(bodies::count() == 1);
    bodies::step();
    bodies::stop();
}

/** How far along z the bones of a body thrown forward ever get, with a wall ahead or none. */
float reach_of_a_throw(bool walled) {
    constexpr float kWallZ = -3.2f;
    stand_facing_z();
    std::vector<level::Wall> walls;
    if (walled) {
        walls.push_back({5, kWallZ, 15, kWallZ, kFloor, kFloor + 3}); // faces the person
    }
    level::lay({level::flat(-40, 60, -54, 46, kFloor)}, walls);
    bodies::start(kRate);
    walk_and_die(0.1f);
    assert(bodies::count() == 1);
    float farthest = kAtZ;
    for (int tick = 0; tick < 200; ++tick) {
        bodies::step();
        animate(0.2f);
        for (U part = 0; part < kParts; ++part) {
            farthest = std::max(farthest, placed(part)[2]);
        }
    }
    bodies::stop();
    return farthest;
}

void a_body_stops_at_a_wall() {
    const float open = reach_of_a_throw(false), walled = reach_of_a_throw(true);
    std::printf("bodies: a thrown body reaches z %.2f, with a wall at -3.20 only %.2f\n",
                double(open), double(walled));
    assert(open > -2.8f && walled < -3.15f);
}

/** Where the parts of a second person come to lie that dies above the spot, with or without a first
 *  one lying there. A replay also runs its fall again from a saved state, to past the landing. */
std::vector<std::array<float, 3>> second_death(bool on_another, bool replay = false) {
    constexpr float kAbove = 1.2f;
    constexpr U kSecond = kPersonBytes;
    stand_facing_z();
    bodies::start(kRate);
    if (on_another) {
        walk_and_die(0);
        for (int tick = 0; tick < 60; ++tick) {
            bodies::step();
        }
    }
    stand_facing_z(kSecond, kAbove);
    const int falls = replay ? 60 : 100;
    const auto fall = [&] {
        walk_and_die(0, kSecond);
        for (int tick = 0; tick < falls; ++tick) {
            bodies::step();
        }
        animate(0, kSecond);
        return save();
    };
    const auto start = save();
    const auto first = fall();
    assert(bodies::count() == (on_another ? 2u : 1u));
    std::vector<std::array<float, 3>> lies;
    for (U part = 0; part < kParts; ++part) {
        lies.push_back(placed(part, kSecond, kAbove));
        assert(distance_of(0, part, kSecond) < 1.5f);
    }
    if (replay) {
        load(start);
        put(kState + kSecond, U{0});
        assert(fall() == first);
    }
    bodies::stop();
    return lies;
}

void a_body_lands_on_another() {
    const auto alone = second_death(false), piled = second_death(true);
    float apart = 0;
    for (U part = 0; part < kParts; ++part) {
        apart = std::max(apart, std::hypot(alone[part][0] - piled[part][0],
                                           alone[part][1] - piled[part][1],
                                           alone[part][2] - piled[part][2]));
    }
    std::printf("bodies: a body in the way moves where another comes to lie by %.2f m\n",
                double(apart));
    assert(apart > 0.08f);
}

void a_death_on_another_replays() {
    (void)second_death(true, true);
}

/** Gives one bone under a place a speed upwards, steps at most a quarter of a second, and tells
 *  whether it sleeps again. It never does so in the tick after one in which it was still fast. */
bool sleeps_again_after_a_nudge(std::array<float, 3> at, float speed) {
    const auto ground = bodies::ground();
    assert(ground);
    const MoTechRay ray{{at[0], at[1] + 2.0f, at[2]}, {0, -1, 0}, 4.0f, 1u << 1};
    MoTechRayHit hit{};
    assert(ground->api->raycast(ground->world, &ray, &hit) == 1);
    MoTechBodyState state{};
    assert(ground->api->body_state(ground->world, hit.body, &state) == MOTECH_OK);
    state.velocity = {0, speed, 0};
    state.resting = 0;
    assert(ground->api->body_set_state(ground->world, hit.body, &state) == MOTECH_OK);
    for (int tick = 0; tick < 15 && state.resting == 0; ++tick) {
        const float before =
            std::hypot(state.velocity.x, state.velocity.y, state.velocity.z); // what the tick sees
        bodies::step();
        assert(ground->api->body_state(ground->world, hit.body, &state) == MOTECH_OK);
        assert(state.resting == 0 || before <= 0.5f);
    }
    return state.resting == 1;
}

/** A second person that died on the first one, both still awake. */
constexpr U kOnTop = kPersonBytes;
void step_ticks(int count) {
    for (int tick = 0; tick < count; ++tick) {
        bodies::step();
    }
}
void two_die_in_a_heap() {
    stand_facing_z();
    bodies::start(kRate);
    walk_and_die(0);
    stand_facing_z(kOnTop, 1.2f);
    walk_and_die(0, kOnTop);
}

/** The ticks in which a heap comes to lie, and those in which it is then put to sleep. */
constexpr int kLies = 100, kSettles = 200;

/** Dead that lie near each other are put to sleep once they have lain for some seconds. The engine
 *  alone needs half a second of stillness, so a slow bone that sleeps again after a quarter of one
 *  was put to sleep. The one that stays wakes when the other leaves. */
void a_settled_heap_sleeps() {
    two_die_in_a_heap();
    step_ticks(kLies + kSettles);
    animate(0, kOnTop);
    assert(bodies::asleep() == 2);
    assert(sleeps_again_after_a_nudge(placed(0, kOnTop), 0.3f));
    (void)sleeps_again_after_a_nudge(placed(0, kOnTop), 8.0f);
    step_ticks(100);
    assert(bodies::asleep() == 2);
    put(kState, U{0}); // the first one lives again and takes its ragdoll along
    bodies::step();
    assert(bodies::count() == 1 && bodies::asleep() == 0);
    bodies::stop();
}

/** A replay across the moment in which a heap is put to sleep ends on the same bytes. */
void a_settled_heap_replays() {
    two_die_in_a_heap();
    step_ticks(kLies);
    const auto start = save();
    const auto settle = [] {
        assert(bodies::asleep() == 0);
        step_ticks(kSettles);
        animate(0, kOnTop);
        assert(bodies::asleep() == 2);
        assert(sleeps_again_after_a_nudge(placed(0, kOnTop), 0.3f));
        (void)sleeps_again_after_a_nudge(placed(0, kOnTop), 8.0f);
        return save();
    };
    const auto first = settle();
    load(start);
    assert(settle() == first);
    bodies::stop();
}

/** A new level takes the place of the old one and its ragdolls leave with it. A level that cannot
 *  be read gives no ragdoll and says why. */
void the_level_follows_the_guest() {
    stand_facing_z();
    bodies::start(kRate);
    walk_and_die(0);
    assert(bodies::count() == 1);
    bodies::step(); // the tick that sees it dead
    put(kState, U{0});
    bodies::step();
    assert(bodies::count() == 0);
    constexpr U kSecond = kPersonBytes;
    stand_facing_z();
    walk_and_die(0);
    stand_facing_z(kSecond);
    level::lay({level::flat(-40, 60, -54, 46, kFloor - 1)});
    walk_and_die(0, kSecond);
    assert(bodies::count() == 1); // the one of the old level left
    for (int tick = 0; tick < 300; ++tick) {
        bodies::step();
    }
    animate(0, kSecond);
    assert(placed(0, kSecond)[1] < kFloor - 0.5f);

    put(kState, U{0});
    animate(0);
    put(game_room_table().count, int32_t{0});
    std::string text = refused_death();
    assert(text == "bodies: no ragdoll, no rooms stand in guest memory\n");
    put(game_room_table().count, int32_t{1});
    put(level::kRecords, U{0x1000000}); // a floor with corners past every count
    text = refused_death();
    assert(text == "bodies: no ragdoll, room 1 cannot be read\n");
    assert(bodies::count() == 1);
    bodies::stop();
}

/** A player who sets nothing gets the ragdolls. */
void ragdolls_are_on_by_default() {
    dfs::Engine engine{"/bodies-defaults"};
    dfs::sim::declare(engine);
    assert(std::string(engine.get(dfs::sim::kRagdollCvar)) == "1");
}

// ---- the corpses the guest copies the dead into, and the fade it gives them
/** Where the corpses lie: each has its prop, object, record and matrices. */
constexpr U kCorpses = 0x180000, kCorpseBytes = 0x4000;
/** The types of a corpse prop, of a free spawn transition and of one that fades a corpse. */
constexpr U kCorpseType = 4096, kFreeSlot = UINT32_MAX, kFadeSlot = 5;
constexpr U kSlots = 14, kSlotBytes = 32, kCorpseRecords = 30;
/** The seconds the console takes to fade a corpse out. */
constexpr float kConsoleFade = 5.0f;

U corpse_prop(U n) {
    return kCorpses + n * kCorpseBytes;
}
U corpse_object(U n) {
    return corpse_prop(n) + 0x1000;
}
U corpse_matrices(U n) {
    return corpse_prop(n) + 0x3000;
}
U slot_at(U i) {
    return game_corpse_table().transitions + i * kSlotBytes;
}
/** The spawn transition that holds a corpse, or kSlots for none. */
U slot_of(U n) {
    for (U i = 0; i < kSlots; ++i) {
        if (get<U>(slot_at(i)) == kFadeSlot && get<U>(slot_at(i) + 12) == corpse_prop(n)) {
            return i;
        }
    }
    return kSlots;
}
void free_every_slot() {
    for (U i = 0; i < kSlots; ++i) {
        put(slot_at(i), kFreeSlot);
    }
    for (U i = 0; i < kCorpseRecords; ++i) {
        put(game_corpse_table().used + i * 4, U{0});
    }
}

/** What the guest does when a death animation ends: it copies the dead person into a corpse, gives
 *  it to a free spawn transition and shows it at the first alpha of its fade. */
void copy_into_corpse(U n) {
    const U prop = corpse_prop(n), object = corpse_object(n), record = prop + 0x2000;
    std::memset(g_ram + prop, 0, kCorpseBytes);
    std::memcpy(g_ram + prop, g_ram + kProp, 0x100);
    put(prop + 8, kCorpseType);
    put(prop + 32, object);
    put(prop + 352, record);
    put(record, n);
    put(game_corpse_table().used + n * 4, U{1});
    put(object, kModel);
    put(object + 4, corpse_matrices(n));
    put(object + 296 + 12, U{120});
    for (U i = 0; i < kSlots; ++i) {
        if (get<U>(slot_at(i)) == kFreeSlot) {
            put(slot_at(i), kFadeSlot);
            put(slot_at(i) + 12, prop);
            put(slot_at(i) + 16, 0.0f);
            return;
        }
    }
    assert(false && "no free spawn transition");
}

/** The guest rebuilds the matrices of a corpse from the frozen death animation, which here stands
 *  where the character was copied, and tells the listener. */
void pose_corpse(U n) {
    for (U i = 0; i < kParts; ++i) {
        const auto &p = kPerson[i].place;
        put(corpse_matrices(n) + i * 64,
            std::array<float, 16>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, p[0], p[1], p[2], 1});
    }
    game_body_hooks().corpse(corpse_object(n), corpse_prop(n));
}
std::array<float, 3> corpse_origin(U n, U part) {
    return get<std::array<float, 3>>(corpse_matrices(n) + part * 64 + 48);
}

/** The guest's tick of its spawn transitions: a corpse fades for five seconds and is deleted. */
void fade_tick() {
    for (U i = 0; i < kSlots; ++i) {
        const U at = slot_at(i);
        if (get<U>(at) != kFadeSlot) {
            continue;
        }
        const float time = get<float>(at + 16) + 1.0f / 60.0f;
        put(at + 16, time);
        if (time >= kConsoleFade) {
            const U prop = get<U>(at + 12);
            put(game_corpse_table().used + get<U>(get<U>(prop + 352)) * 4, U{0});
            put(get<U>(prop + 32), U{0});
            put(prop + 8, U{0});
            put(at, kFreeSlot);
        }
    }
}

/** Kills the person, lets its death run and copies it into a corpse. */
void die_into_corpse(U n) {
    put(kState, U{0});
    // A walking death that has come to rest, as in a_kill_falls_and_rests.
    for (int i = 0; i < 3; ++i) {
        animate(0.03f * float(i));
        bodies::step();
    }
    kill();
    for (int i = 0; i < 300; ++i) {
        animate(0.09f);
        bodies::step();
    }
    copy_into_corpse(n);
}

/** The guest gives the character its next life. */
void live_again() {
    put(kState, U{0});
    animate(0);
    bodies::step();
}

/** The farthest a bone of a corpse stands from where a pose had it. */
float farthest_from(U n, const std::array<std::array<float, 3>, kParts> &pose) {
    float worst = 0;
    for (U part = 0; part < kParts; ++part) {
        const auto at = corpse_origin(n, part);
        worst = std::max(
            worst, std::hypot(at[0] - pose[part][0], at[1] - pose[part][1], at[2] - pose[part][2]));
    }
    return worst;
}

std::array<std::array<float, 3>, kParts> pose_of_person() {
    std::array<std::array<float, 3>, kParts> pose{};
    for (U part = 0; part < kParts; ++part) {
        pose[part] = origin(part);
    }
    return pose;
}

/** The ragdoll moves on to the corpse, so nothing snaps back to the guest's death pose when the
 *  fade starts, while the character starts a new life or after it. */
void a_corpse_keeps_the_ragdoll_pose(int fade) {
    lay_out();
    free_every_slot();
    bodies::start(kRate);
    bodies::keep_corpses(fade);
    die_into_corpse(0);
    animate(0);
    const auto lies = pose_of_person();
    std::printf("bodies: the hips lie at %.2f m before the copy\n", double(lies[0][1]));
    assert(lies[0][1] < 0.6f); // fallen, far from the death pose of the guest
    pose_corpse(0);
    float worst = farthest_from(0, lies);
    // Until it lives again the dead character shows the same pose.
    animate(0);
    assert(std::fabs(origin(0)[1] - lies[0][1]) < 0.02f);
    live_again();
    assert(bodies::count() == 1);
    assert(origin(0)[1] == 1.0f); // the new life is drawn as the guest animates it
    for (int tick = 0; tick < 200; ++tick) {
        fade_tick();
        pose_corpse(0);
        worst = std::max(worst, farthest_from(0, lies));
        bodies::step();
    }
    std::printf("bodies: with fade %d the corpse moved %.3f m from the ragdoll pose\n", fade,
                double(worst));
    assert(worst < 0.02f && bodies::count() == 1);
    bodies::stop();
}

/** With 0 the guest's own fade runs, and the ragdoll leaves when the corpse is deleted. */
void the_console_timing_is_kept() {
    lay_out();
    free_every_slot();
    bodies::start(kRate);
    bodies::keep_corpses(0);
    die_into_corpse(0);
    pose_corpse(0);
    assert(slot_of(0) < kSlots && get<U>(corpse_object(0) + 296 + 12) == 120);
    live_again();
    int ticks = 0;
    while (get<U>(corpse_prop(0) + 8) == kCorpseType) {
        assert(bodies::count() == 1);
        fade_tick();
        bodies::step();
        ++ticks;
    }
    assert(ticks >= 298 && ticks <= 300);
    bodies::step();
    assert(bodies::count() == 0);
    bodies::stop();
}

/** A player who sets nothing has each corpse lie ten minutes, and the delay takes -1 and up. */
void the_corpse_delay_is_ten_minutes_by_default() {
    dfs::Engine engine{"/bodies-corpses"};
    dfs::sim::declare(engine);
    assert(std::string(engine.get(dfs::sim::kCorpseFadeCvar)) == "600");
    assert(engine.set(dfs::sim::kCorpseFadeCvar, "-1"));
    assert(engine.set(dfs::sim::kCorpseFadeCvar, "0"));
    assert(!engine.set(dfs::sim::kCorpseFadeCvar, "-2"));
    assert(!engine.set(dfs::sim::kCorpseFadeCvar, "ten"));
    assert(std::string(engine.get(dfs::sim::kCorpseFadeCvar)) == "0");
}

/** With nothing set the corpse lies ten minutes of ticks and then fades as on the console. */
void a_corpse_lies_ten_minutes_by_default() {
    // It falls on a fast clock and lies on a slow one, so ten minutes are few ticks. Both take
    // collision steps of a 60th of a second, as a saved world asks of the one that loads it.
    constexpr MoTechTickRate kFast = {60, MOTECH_NS_PER_SECOND}, kSlow = {1, MOTECH_NS_PER_SECOND};
    constexpr int kTenMinutes = 600;
    lay_out();
    free_every_slot();
    bodies::start(kFast);
    die_into_corpse(0);
    const auto lies = save();
    bodies::stop();
    bodies::start(kSlow);     // nothing sets the delay
    assert(bodies::ground()); // a state names the mesh of its level, so that stands first
    load(lies);
    assert(bodies::count() == 1 && bodies::asleep() == 1);
    pose_corpse(0);
    assert(slot_of(0) == kSlots && get<U>(corpse_object(0) + 296 + 12) == 0);
    live_again();
    int ticks = 1;
    while (slot_of(0) == kSlots && ticks <= kTenMinutes + 1) {
        fade_tick();
        bodies::step();
        ++ticks;
    }
    assert(ticks >= kTenMinutes - 1 && ticks <= kTenMinutes + 1);
    assert(get<float>(slot_at(slot_of(0)) + 16) == 0.0f);
    for (int tick = 0; tick < 301; ++tick) {
        fade_tick();
        bodies::step();
    }
    assert(get<U>(corpse_prop(0) + 8) != kCorpseType && bodies::count() == 0);
    bodies::stop();
}

/** Kills the person at a spot of its own and copies it into a corpse at once. */
void die_apart(U n) {
    put(kState, U{0});
    put(kProp + 48, std::array<float, 3>{-35.0f + 4.0f * float(n), kFloor, -4.0f});
    // Two frames at the new spot, so the ragdoll starts at rest.
    animate(0);
    animate(0);
    kill();
    copy_into_corpse(n);
}

/** With -1 the corpses of one character pile up while it lives on, until the guest's records run
 *  short, when the oldest one fades. */
void corpses_pile_when_they_never_fade() {
    lay_out();
    free_every_slot();
    bodies::start(kRate);
    bodies::keep_corpses(bodies::kNeverFade);
    constexpr U kDeaths = bodies::kMaxHeldCorpses + 1;
    for (U n = 0; n < kDeaths; ++n) {
        die_apart(n);
        pose_corpse(n);
        live_again();
        fade_tick();
        if (n < bodies::kMaxHeldCorpses) {
            assert(bodies::count() == n + 1 && slot_of(n) == kSlots && slot_of(0) == kSlots);
        }
    }
    // One too many: the oldest one alone went back to fade.
    assert(slot_of(0) < kSlots);
    for (U n = 1; n < kDeaths; ++n) {
        assert(slot_of(n) == kSlots);
    }
    // The guest runs its fade out, and the ragdoll of the deleted corpse leaves.
    for (int tick = 0; tick < 301; ++tick) {
        fade_tick();
    }
    bodies::step();
    assert(bodies::count() == bodies::kMaxHeldCorpses);
    // None of the held ones shows the standing pose of the guest, whose hips are at one meter.
    for (U n = 1; n < kDeaths; ++n) {
        pose_corpse(n);
        assert(corpse_origin(n, 0)[1] < 0.999f);
    }
    bodies::stop();
}

/** A saved state from before a corpse appears runs to the same bytes again. */
void a_corpse_replays() {
    lay_out();
    free_every_slot();
    bodies::start(kRate);
    bodies::keep_corpses(1);
    die_into_corpse(0);
    const std::vector<uint8_t> ram(g_ram + kCorpses, g_ram + kCorpses + kCorpseBytes);
    const auto slots = get<std::array<U, kSlots * kSlotBytes / 4>>(slot_at(0));
    const auto start = save();
    const auto run = [] {
        pose_corpse(0);
        put(kState, U{0});
        for (int i = 0; i < 100; ++i) {
            bodies::step();
        }
        return save();
    };
    const auto first = run();
    assert(slot_of(0) < kSlots); // a second has passed
    load(start);
    std::memcpy(g_ram + kCorpses, ram.data(), ram.size());
    put(slot_at(0), slots);
    put(kState, kDead);
    assert(run() == first);
    bodies::stop();
}

// ---- blends, pushes and explosions
constexpr U kKiller = kPersonBytes;
constexpr int32_t kSpreadWeapon = 30, kNoWeapon = -1;

/** A victim that faces along z with a killer three meters to its side, holding a weapon. */
void face_off(int32_t weapon) {
    lay_out(kKiller);
    stand_facing_z();
    put(kProp + kKiller + 48, std::array<float, 3>{kAtX - 3.0f, kFloor, kAtZ});
    put(kCharacter + kKiller + 260, weapon);
    bodies::start(kRate);
    for (int i = 0; i < 3; ++i) {
        animate(0);
        bodies::step();
    }
}
void killed_by_killer() {
    game_body_hooks().killed(kCharacter + kKiller, kCharacter, {});
    put(kState, kDead);
}
/** Runs ticks while the animation stands still. */
void stand_ticks(int count) {
    for (int i = 0; i < count; ++i) {
        animate(0);
        bodies::step();
    }
}
/** How far the hips moved towards x, away from the killer, after a death with a weapon. */
float thrown(int32_t weapon) {
    face_off(weapon);
    killed_by_killer();
    stand_ticks(kClipTicks + 30);
    const float x = origin(0)[0];
    bodies::stop();
    return x;
}

/** A shot throws the dead away from the killer, and a number that names no weapon does not. */
void a_shot_throws_the_dead() {
    const float pushed = thrown(kSpreadWeapon), dropped = thrown(kNoWeapon);
    std::printf("bodies: a shot carried the hips %.2f m, without one %.2f m\n", double(pushed),
                double(dropped));
    assert(pushed > dropped + 0.25f && pushed > 0.25f);
}

// ---- the release marks of the death clips
/** A clip that has a mark well past the time of a clip without one. */
constexpr U kMarkedClip = 580;

/** The ticks a death follows the marked clip. */
int marked_ticks() {
    U ticks = 0;
    assert(motech_death_release_ticks(&bodies::death_marks(), kMarkedClip, kRate, &ticks) ==
           MOTECH_OK);
    assert(ticks > U{kClipTicks} + 10);
    return static_cast<int>(ticks);
}

/** The game and data/death_clips.tsv hold the same marks in the same order, and MoTech takes them.
 */
void the_marks_agree_with_the_clip_table() {
    const MoTechDeathProfile &marks = bodies::death_marks();
    assert(motech_death_profile_check(&marks) == MOTECH_OK);
    std::istringstream table{std::string(dfs::test::kDeathClips)};
    size_t rows = 0;
    for (std::string line; std::getline(table, line);) {
        if (line.empty() || line.front() < '0' || line.front() > '9') {
            continue; // a remark or the names of the columns
        }
        assert(rows < marks.mark_count);
        const MoTechDeathMark &mark = marks.marks[rows++];
        assert(std::stoul(line) == mark.clip);
        assert(std::stod(line.substr(line.rfind('\t') + 1)) == mark.release_seconds);
    }
    assert(rows == marks.mark_count && rows > 0);
}

/** A clip with a mark keeps the body past the time of a clip without one, up to its mark. */
void a_marked_clip_keeps_the_body_to_its_mark() {
    face_off(kNoWeapon);
    put(kAnimation, kMarkedClip);
    killed_by_killer();
    stand_ticks(marked_ticks());
    assert(bodies::count() == 0 && bodies::moves(kObject));
    stand_ticks(1);
    assert(bodies::count() == 1);
    bodies::stop();
}

/** An explosion takes a body from its clip: at the time of a clip without a mark when it killed,
 *  and at once when it comes later. */
void an_explosion_takes_a_body_from_its_clip() {
    const std::array<float, 3> centre = {kAtX, kFloor, kAtZ - 1.0f};
    face_off(kNoWeapon);
    put(kAnimation, kMarkedClip);
    game_body_hooks().blasted(0x500000, centre.data(), 4.0f);
    killed_by_killer();
    stand_ticks(kClipTicks);
    assert(bodies::count() == 0);
    stand_ticks(1);
    assert(bodies::count() == 1);
    bodies::stop();
    face_off(kNoWeapon);
    put(kAnimation, kMarkedClip);
    killed_by_killer();
    stand_ticks(kClipTicks + 5);
    assert(bodies::count() == 0);
    game_body_hooks().blasted(0x500000, centre.data(), 4.0f);
    stand_ticks(1);
    assert(bodies::count() == 1);
    bodies::stop();
}

/** A clip that no viewport shows any more gives its body up while its last pose is fresh. */
void an_unseen_clip_gives_its_body_up() {
    face_off(kNoWeapon);
    put(kAnimation, kMarkedClip);
    killed_by_killer();
    stand_ticks(10);
    for (int i = 0; i < 5; ++i) { // the tenth tick aged the pose once
        assert(bodies::count() == 0);
        bodies::step();
    }
    assert(bodies::count() == 1);
    bodies::stop();
}

/** A shot pushes a body less the longer its clip ran, since the clip showed the push. */
void a_late_release_is_pushed_less() {
    const auto pushed = [](U clip, int ticks) {
        face_off(kSpreadWeapon);
        put(kAnimation, clip);
        killed_by_killer();
        stand_ticks(ticks + 1);
        const float from = origin(0)[0];
        stand_ticks(10);
        const float x = origin(0)[0] - from;
        bodies::stop();
        return x;
    };
    const float early = pushed(0, kClipTicks), late = pushed(kMarkedClip, marked_ticks());
    std::printf("bodies: a shot carried a body %.2f m at 0.4 s and %.2f m at its mark\n",
                double(early), double(late));
    assert(late > 0.02f && late < 0.8f * early);
}

/** A death that no shot and no blast pushes still tips over, so no character stays standing. */
void an_unpushed_death_tips_over() {
    face_off(kNoWeapon);
    const auto before = origin(3);
    game_body_hooks().killed(kCharacter, kCharacter, {});
    put(kState, kDead);
    stand_ticks(kClipTicks + 15);
    animate(0);
    const float moved = std::hypot(origin(3)[0] - before[0], origin(3)[2] - before[2]);
    std::printf("bodies: an unpushed death tipped by %.3f m in 15 ticks\n", double(moved));
    assert(moved > 0.03f);
    bodies::stop();
}

/** A death follows its animation while its strength lasts. */
void a_death_follows_its_animation() {
    const auto spread = [](float kick) {
        lay_out();
        bodies::start(kRate);
        for (int i = 0; i < 3; ++i) {
            throw_pose({});
            bodies::step();
        }
        kill();
        for (int i = 0; i <= kClipTicks; ++i) {
            throw_pose({});
            bodies::step();
        }
        for (int i = 0; i < 12; ++i) {
            throw_pose({0, 0, kick, 0});
            bodies::step();
        }
        throw_pose({0, 0, kick, 0});
        const float apart = distance(7, 11);
        bodies::stop();
        return apart;
    };
    lay_out();
    bodies::start(kRate); // a pose is heard by the listener
    throw_pose({0, 0, 0.8f, 0});
    const float wanted = distance(7, 11);
    bodies::stop();
    const float kicked = spread(0.8f), still = spread(0);
    std::printf("bodies: feet %.2f m apart for a kicking death, %.2f for a still one, %.2f "
                "animated\n",
                double(kicked), double(still), double(wanted));
    assert(std::fabs(kicked - wanted) < std::fabs(still - wanted));
}

/** An explosion throws the dead it kills and the dead it finds, each only once. */
void an_explosion_throws() {
    const std::array<float, 3> centre = {kAtX, kFloor, kAtZ - 1.0f};
    const auto heard = [&](U particle) {
        game_body_hooks().blasted(particle, centre.data(), 4.0f);
    };
    face_off(kNoWeapon);
    heard(0x500000);
    killed_by_killer();
    for (int i = 0; i < kClipTicks + 20; ++i) {
        heard(0x500000);
        stand_ticks(1);
    }
    const float flew = origin(0)[2];
    assert(flew > 0.5f);
    stand_ticks(300);
    const float rests = origin(0)[2];
    heard(0x500000); // another explosion, since the first one was gone for a while
    stand_ticks(20);
    std::printf("bodies: a blast carried the hips %.2f m, a second one %.2f m more\n", double(flew),
                double(origin(0)[2] - rests));
    assert(origin(0)[2] - rests > 0.2f);
    bodies::stop();
}

/** A hit that does not kill pushes a limb of the living, which then blends back to its animation.
 *  A kill during the flinch takes the same ragdoll. */
void a_hit_flinches_the_living() {
    face_off(kSpreadWeapon);
    const std::vector<uint8_t> animated(g_ram + kMatrices, g_ram + kMatrices + kParts * 64);
    const auto pose = [] {
        return std::vector<uint8_t>(g_ram + kMatrices, g_ram + kMatrices + kParts * 64);
    };
    game_body_hooks().hit(kCharacter + kKiller, kCharacter, 0);
    assert(bodies::count() == 1 && !bodies::moves(kObject));
    stand_ticks(3);
    animate(0);
    assert(pose() != animated);
    stand_ticks(30);
    animate(0);
    assert(bodies::count() == 0 && pose() == animated);
    game_body_hooks().hit(kCharacter + kKiller, kCharacter, 11);
    stand_ticks(2);
    killed_by_killer();
    // The flinch ends with the kill, so the clip shows as the guest draws it.
    animate(0);
    assert(bodies::count() == 0 && bodies::moves(kObject) && pose() == animated);
    stand_ticks(60);
    assert(bodies::count() == 1);
    bodies::stop();
}

/** A rollback through a hit, an explosion and a kill ends on the same bytes. */
void a_blend_replays() {
    face_off(kSpreadWeapon);
    const auto run = [] {
        const std::array<float, 3> centre = {kAtX, kFloor, kAtZ - 1.0f};
        for (int i = 0; i < 90; ++i) {
            if (i == 3) {
                game_body_hooks().hit(kCharacter + kKiller, kCharacter, 0);
            }
            if (i == 20) {
                game_body_hooks().blasted(0x500000, centre.data(), 4.0f);
                game_body_hooks().killed(kCharacter + kKiller, kCharacter, {});
                put(kState, kDead);
            }
            animate(0);
            bodies::step();
        }
        return save();
    };
    const auto start = save();
    const auto first = run();
    load(start);
    put(kState, U{0});
    const auto second = run();
    assert(first == second && first != start);
    bodies::stop();
}

/** A row explodes exactly when its bullet does, and every number past the rows names nothing. */
void the_weapon_rows_agree_with_their_bullets() {
    for (int32_t number = 0; number < dfs::impulse::kWeaponCount; ++number) {
        const auto row = dfs::impulse::weapon(number);
        assert(row && (row->blast > 0) == (row->bullet >= 8 && row->bullet < 19));
    }
    assert(dfs::impulse::kWeaponCount == 33);
    assert(!dfs::impulse::weapon(-1) && !dfs::impulse::weapon(33));
}

// ---- the guest functions the hits and the explosions are heard from
constexpr U kBodyPartHit = 0x2211a8, kExplosionTick = 0x29d530, kExplosionDamage = 0x2751c0;
constexpr U kParticle = 0x500000;
std::array<uint32_t, 6> g_damage{};
float g_radius = 0;
std::array<uint32_t, 3> g_hit{};
int g_heard_blasts = 0;

void explosion_damage(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    for (size_t i = 0; i < g_damage.size(); ++i) {
        g_damage[i] = getRegU32(ctx, 4 + static_cast<int>(i));
    }
    g_radius = ctx->f[12];
    ctx->pc = getRegU32(ctx, 31);
}

/** The guest functions tell the listener, and an explosion still does its damage with the same
 *  arguments, with a listener and without. */
void the_guest_is_heard() {
    lay_out();
    assert(game_register_native_promotions("us-2.0"));
    assert(game_promote_address(kExplosionDamage, explosion_damage));
    game_set_body_runner(return_to_caller);
    put(kParticle + 12, 4.5f);
    put(kParticle + 932, U{7});
    put(kParticle + 960, U{9});
    put(kParticle + 964, U{11});
    const std::array<uint32_t, 6> wanted = {11, kParticle + 28, 7, kParticle + 936, kParticle + 948,
                                            9};
    GameBodyHooks hooks{};
    hooks.hit = [](uint32_t shooter, uint32_t victim, uint32_t part) {
        g_hit = {shooter, victim, part};
    };
    hooks.blasted = [](uint32_t particle, const float *, float radius) {
        g_heard_blasts += particle == kParticle && radius == 4.5f ? 1 : 0;
    };
    for (const bool listening : {true, false}) {
        game_set_body_hooks(listening ? hooks : GameBodyHooks{});
        g_damage = {};
        Guest guest;
        guest.ctx.r[4] = _mm_cvtsi32_si128(static_cast<int>(kParticle));
        game_promote_lookup(kExplosionTick)(g_ram, &guest.ctx, &guest.runtime);
        assert(g_damage == wanted && g_radius == 4.5f);
    }
    assert(g_heard_blasts == 1);
    game_set_body_hooks(hooks);
    Guest guest;
    guest.ctx.r[4] = _mm_cvtsi32_si128(0);
    guest.ctx.r[5] = _mm_cvtsi32_si128(static_cast<int>(kCharacter));
    guest.ctx.r[6] = _mm_cvtsi32_si128(3);
    game_promote_lookup(kBodyPartHit)(g_ram, &guest.ctx, &guest.runtime);
    assert((g_hit == std::array<uint32_t, 3>{0, kCharacter, 3}));
    game_set_body_hooks({});
    game_promote_clear();
}
} // namespace

/** Before the simulation starts its cvars decide, and a retired world hears no kill. */
void the_ragdolls_stop_and_start() {
    assert(dfs::sim::apply_bodies(false, 0).empty() && !dfs::bodies::listening());
    dfs::bodies::start({60, MOTECH_NS_PER_SECOND});
    assert(dfs::bodies::listening());
    dfs::bodies::retire();
    assert(!dfs::bodies::listening() && dfs::bodies::count() == 0);
}

/** NTSC takes one collision step a tick and PAL, a longer field, two. */
void a_longer_tick_takes_more_collision_steps() {
    assert(dfs::bodies::collision_steps({60000, 1001 * MOTECH_NS_PER_SECOND}) == 1);
    assert(dfs::bodies::collision_steps({50, MOTECH_NS_PER_SECOND}) == 2);
    assert(dfs::bodies::collision_steps({984, MOTECH_NS_PER_SECOND}) == 1);
    assert(dfs::bodies::collision_steps({30, MOTECH_NS_PER_SECOND}) == 2);
}

int main(int argc, char **argv) {
    test_begin();
    dfs::sys::fake_diagnostics().headless = true;
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    g_ram = ram.data();
    CaseGroup cases(argc, argv);
    cases.run("off_changes_nothing", off_changes_nothing);
    cases.run("the_ragdolls_stop_and_start", the_ragdolls_stop_and_start);
    cases.run("a_living_character_keeps_its_pose", a_living_character_keeps_its_pose);
    cases.run("a_kill_falls_and_rests", a_kill_falls_and_rests);
    cases.run("a_death_replays", a_death_replays);
    cases.run("a_death_follows_its_clip_into_the_air", a_death_follows_its_clip_into_the_air);
    cases.run("many_die", many_die);
    cases.run("a_full_world_steps", a_full_world_steps);
    cases.run("a_full_heap_saves", a_full_heap_saves);
    cases.run("blast_37", [] { assert(a_blast_stays_whole({37, MOTECH_NS_PER_SECOND}, false)); });
    cases.run("blast_37_stale",
              [] { assert(a_blast_stays_whole({37, MOTECH_NS_PER_SECOND}, true)); });
    cases.run("blast_60", [] { assert(a_blast_stays_whole({60, MOTECH_NS_PER_SECOND}, false)); });
    cases.run("blast_60_stale",
              [] { assert(a_blast_stays_whole({60, MOTECH_NS_PER_SECOND}, true)); });
    cases.run("blast_984", [] { assert(a_blast_stays_whole({984, MOTECH_NS_PER_SECOND}, false)); });
    cases.run("blast_984_stale",
              [] { assert(a_blast_stays_whole({984, MOTECH_NS_PER_SECOND}, true)); });
    cases.run("a_shot_throws_the_dead", a_shot_throws_the_dead);
    cases.run("an_unpushed_death_tips_over", an_unpushed_death_tips_over);
    cases.run("a_death_follows_its_animation", a_death_follows_its_animation);
    cases.run("an_explosion_throws", an_explosion_throws);
    cases.run("a_hit_flinches_the_living", a_hit_flinches_the_living);
    cases.run("a_blend_replays", a_blend_replays);
    cases.run("the_weapon_rows_agree_with_their_bullets", the_weapon_rows_agree_with_their_bullets);
    cases.run("the_guest_is_heard", the_guest_is_heard);
    cases.run("a_broken_character_is_left_alone", a_broken_character_is_left_alone);
    cases.run("a_shared_matrix_moves_once", a_shared_matrix_moves_once);
    cases.run("a_bot_killed_unshown_falls_whole", a_bot_killed_unshown_falls_whole);
    cases.run("a_bone_out_of_reach_is_named", a_bone_out_of_reach_is_named);
    cases.run("a_shapeless_bone_is_refused", a_shapeless_bone_is_refused);
    cases.run("a_refused_creation_is_skipped", a_refused_creation_is_skipped);
    cases.run("a_foot_on_the_floor_still_falls", a_foot_on_the_floor_still_falls);
    cases.run("a_body_lies_on_a_slope", a_body_lies_on_a_slope);
    cases.run("a_body_falls_down_stairs", a_body_falls_down_stairs);
    cases.run("a_body_stops_at_a_wall", a_body_stops_at_a_wall);
    cases.run("a_body_lands_on_another", a_body_lands_on_another);
    cases.run("a_death_on_another_replays", a_death_on_another_replays);
    cases.run("a_settled_heap_sleeps", a_settled_heap_sleeps);
    cases.run("a_settled_heap_replays", a_settled_heap_replays);
    cases.run("the_level_follows_the_guest", the_level_follows_the_guest);
    cases.run("ragdolls_are_on_by_default", ragdolls_are_on_by_default);
    cases.run("keeps_the_pose_at_once", [] { a_corpse_keeps_the_ragdoll_pose(0); });
    cases.run("keeps_the_pose_after_the_delay",
              [] { a_corpse_keeps_the_ragdoll_pose(bodies::kDefaultCorpseFade); });
    cases.run("the_console_timing_is_kept", the_console_timing_is_kept);
    cases.run("the_corpse_delay_is_ten_minutes_by_default",
              the_corpse_delay_is_ten_minutes_by_default);
    cases.run("a_corpse_lies_ten_minutes_by_default", a_corpse_lies_ten_minutes_by_default);
    cases.run("corpses_pile_when_they_never_fade", corpses_pile_when_they_never_fade);
    cases.run("a_corpse_replays", a_corpse_replays);
    cases.run("a_longer_tick_takes_more_collision_steps", a_longer_tick_takes_more_collision_steps);
    cases.run("the_marks_agree_with_the_clip_table", the_marks_agree_with_the_clip_table);
    cases.run("a_marked_clip_keeps_the_body_to_its_mark", a_marked_clip_keeps_the_body_to_its_mark);
    cases.run("an_explosion_takes_a_body_from_its_clip", an_explosion_takes_a_body_from_its_clip);
    cases.run("an_unseen_clip_gives_its_body_up", an_unseen_clip_gives_its_body_up);
    cases.run("a_late_release_is_pushed_less", a_late_release_is_pushed_less);
    g_ram = nullptr;
    return test_finish();
}
