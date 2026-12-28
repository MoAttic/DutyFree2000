// SPDX-License-Identifier: GPL-3.0-or-later
// One round trip of the whole state of a match: the guest of real MIPS code, the host side of its
// kernel, and a world of MoTech with two ragdolls or a heap of them. The state goes through the set
// that a rollback uses. The bytes and the replay are cases of their own, since each saves the whole
// state, and the heap is one since it costs more physics time.
#include "boot/game_bodies.h"
#include "boot/game_sim.h"
#include "dfs_check.h"
#include "ee/guest_parts.h"
#include "ee/guest_state.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/guest_program.h"
#include "fakes/ragdoll_person.h"
#include "g_r5900_interp.h"
#include "gs/gs_state.h"
#include "iop/pad.h"
#include "shim.h"
#include "sys/sys_public.h"
#include "sys/sys_watch.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace dfs::test;
namespace bodies = dfs::bodies;

namespace {
constexpr MoTechTickRate kRate = {60000, 1001 * MOTECH_NS_PER_SECOND};
/** The people stand behind the program, the pads and the stacks. */
constexpr U kFirstPerson = 0x300000;
/** Two are enough to show that every body comes back, and each costs physics time. */
constexpr U kPeople = 2;
/** A heap on one spot, small enough to leave a loaded runner room in the budget. */
constexpr U kHeap = 8;
/** The ticks a rollback runs again to correct a guess. */
constexpr unsigned kCorrection = 8;
constexpr U offset_of(U index) {
    return kFirstPerson + index * person::kPersonBytes;
}
/** The people of the running case. */
U g_people = kPeople;

/** Runs one tick: every person takes its pose, then the guest and the bodies step. */
void run_tick(uint64_t tick) {
    for (U i = 0; i < g_people; ++i) {
        person::animate(0.01f * float(tick), offset_of(i));
    }
    MoTechMoveCmd cmds[MOTECH_PARTICIPANT_MAX]{};
    for (unsigned player = 0; player < 2; ++player) {
        PadInput pad;
        pad.buttons = static_cast<uint16_t>((tick * 37 + player * 5) & 0xFFFF);
        cmds[player] = dfs::sim::command_of(pad, tick);
    }
    const MoTechSimInput input{tick, 3, cmds};
    const auto &ops = dfs::sim::ops();
    assert(ops.step_world(ops.self, &input) == MOTECH_OK);
    dfs::sim::check();
}
void run_ticks(uint64_t &tick, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        run_tick(tick++);
    }
}

/** A buffer for one saved state, whose pages the first save touches. */
struct Block {
    std::unique_ptr<uint8_t[]> bytes;
    size_t capacity, size = 0;

    Block()
        : bytes(std::make_unique_for_overwrite<uint8_t[]>(
              motech_state_bytes(&dfs::sim::ops().state))),
          capacity(motech_state_bytes(&dfs::sim::ops().state)) {}
    void save() {
        assert(motech_state_save(&dfs::sim::ops().state, bytes.get(), capacity, &size) ==
               MOTECH_OK);
    }
    void restore() const {
        assert(motech_state_restore(&dfs::sim::ops().state, bytes.get(), size) == MOTECH_OK);
    }
    bool operator==(const Block &other) const {
        return size == other.size && std::memcmp(bytes.get(), other.bytes.get(), size) == 0;
    }
};

uint64_t digest() {
    MoTechStateHash hash{};
    assert(motech_state_hash(&dfs::sim::ops().state, &hash) == MOTECH_OK);
    return hash.total;
}

/** Lays the people on one spot, lets them live for two ticks and kills them all. */
void everyone_falls(uint64_t &tick) {
    for (U i = 0; i < g_people; ++i) {
        person::lay_out(offset_of(i));
    }
    bodies::start(kRate);
    run_ticks(tick, 2);
    for (U i = 0; i < g_people; ++i) {
        person::kill(offset_of(i));
    }
    run_ticks(tick, person::kClipTicks + 1);
    assert(bodies::count() == g_people);
    run_ticks(tick, 2);
}

/** A restore gives back every byte that was saved. */
void a_restore_gives_back_every_byte(uint64_t &tick) {
    guest_watch(true);
    Block start, again;
    start.save();
    const auto hips = person::origin(0, offset_of(0));
    const U wakes = get(kWakes);

    run_ticks(tick, 3);
    assert(get(kWakes) > wakes);
    assert(person::origin(0, offset_of(0)) != hips); // the ragdolls moved the guest
    start.restore();
    assert(bodies::count() == kPeople && get(kWakes) == wakes);
    assert(person::origin(0, offset_of(0)) == hips);
    again.save();
    assert(start == again);
    guest_watch(false);
}

/** The same commands from a restored state end on the same digest. */
void a_replay_ends_the_same(uint64_t &tick) {
    guest_watch(true);
    Block start;
    start.save();
    const uint64_t before = digest(), first_tick = tick;
    const U wakes = get(kWakes);

    run_ticks(tick, 3);
    const uint64_t ahead = digest();
    assert(ahead != before && get(kWakes) > wakes);
    start.restore();
    assert(digest() == before && bodies::count() == kPeople && get(kWakes) == wakes);
    tick = first_tick;
    run_ticks(tick, 3);
    assert(digest() == ahead);
    guest_watch(false);
}

/** A heap of ragdolls runs the ticks of a correction inside the budget. They pile: all died in one
 * pose on one spot, so only pushing each other can set them apart. */
void a_heap_runs_a_correction(uint64_t &tick) {
    run_ticks(tick, kCorrection);
    assert(bodies::count() == kHeap);
    assert(person::origin(0, offset_of(0)) != person::origin(0, offset_of(kHeap - 1)));
}

/** Runs a case on a match in which everyone has just fallen. */
template <class Case> void in_a_fallen_match(Case &&body, U people = kPeople) {
    g_people = people;
    uint64_t tick = 0;
    everyone_falls(tick);
    body(tick);
    bodies::stop();
}

/** Ends the program, which never returns by itself. */
struct Finished {};
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    auto &diag = dfs::sys::fake_diagnostics();
    diag.native_promote = false;
    diag.realtime = false;
    diag.headless = true;
    const dfs::sys::WatchedMemory ram(PS2_RAM_SIZE);
    load_program(ram.data(), true);
    k_set_core({r5900_interpret, r5900_resume});
    shim_set_limit(UINT64_MAX);
    k_init();
    gs_init();
    pad_init("");
    auto game = GetGameAPI(shim_imports());
    assert(game);
    try {
        (void)game->boot(ram.data(), kBase, [&] {
            open_port(0, 0, kPadBuffer);
            open_port(1, 0, kSecondPad);
            cases.run("bytes", [] { in_a_fallen_match(a_restore_gives_back_every_byte); });
            cases.run("replay", [] { in_a_fallen_match(a_replay_ends_the_same); });
            cases.run("heap", [] { in_a_fallen_match(a_heap_runs_a_correction, kHeap); });
            throw Finished{};
        });
        assert(false && "the program returned");
    } catch (const Finished &) {
        std::printf("guest rollback: every check passed\n");
    }
    k_shutdown();
    return test_finish();
}
