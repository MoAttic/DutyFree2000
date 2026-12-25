// SPDX-License-Identifier: GPL-3.0-or-later
// One round trip of the whole state of a match: the guest of real MIPS code, the host side of its
// kernel, and a world of MoTech with as many ragdolls as it holds. The state goes through the set
// that a rollback uses. A number of rounds on the command line times it. It runs a whole guest and
// a physics world, so it is a harness test.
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
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace dfs::test;
namespace bodies = dfs::bodies;

namespace {
constexpr MoTechTickRate kRate = {60000, 1001 * MOTECH_NS_PER_SECOND};
/** One tick of that rate, which holds a whole correction in a match. */
constexpr double kTickUs = 1e6 * 1001 / 60000;
/** The people stand behind the program, the pads and the stacks. */
constexpr U kFirstPerson = 0x300000;
constexpr U kPeople = bodies::kMaxBodies;
constexpr U offset_of(U index) {
    return kFirstPerson + index * person::kPersonBytes;
}

/** Runs one tick: every person takes its pose, then the guest and the bodies step. */
void run_tick(uint64_t tick) {
    for (U i = 0; i < kPeople; ++i) {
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

/** The bytes that the bodies take in the state. */
size_t body_bytes() {
    std::vector<uint8_t> room(size_t{2} << 20);
    dfs::guest::StateIo io(dfs::guest::StateIo::Direction::Save, room);
    walk_bodies(io);
    assert(io.ok());
    return io.used();
}

/** Lays the people, lets them live for two ticks and kills them all. */
void everyone_falls(uint64_t &tick) {
    for (U i = 0; i < kPeople; ++i) {
        person::lay_out(offset_of(i));
    }
    bodies::start(kRate);
    run_ticks(tick, 2);
    for (U i = 0; i < kPeople; ++i) {
        person::kill(offset_of(i));
    }
    assert(bodies::count() == kPeople);
    run_ticks(tick, 2);
}

/** A restore gives back every byte, and the same commands then end on the same digest. */
void a_round_trip_is_exact(uint64_t &tick) {
    guest_watch(true);
    Block start, again;
    start.save();
    const uint64_t before = digest(), first_tick = tick;
    const auto hips = person::origin(0, offset_of(0));
    const U wakes = get(kWakes);

    run_ticks(tick, 3);
    const uint64_t ahead = digest();
    assert(ahead != before && get(kWakes) > wakes);
    assert(person::origin(0, offset_of(0)) != hips); // the ragdolls moved the guest
    start.restore();
    assert(digest() == before && bodies::count() == kPeople && get(kWakes) == wakes);
    assert(person::origin(0, offset_of(0)) == hips);
    again.save();
    assert(start == again);
    tick = first_tick;
    run_ticks(tick, 3);
    assert(digest() == ahead);
    guest_watch(false);
}

using Samples = std::vector<double>;

/** Runs an action and notes its time in microseconds. */
template <class Action> double timed(Samples &into, Action action) {
    const uint64_t start = dfs::sys::monotonic_ns();
    action();
    into.push_back(double(dfs::sys::monotonic_ns() - start) / 1e3);
    return into.back();
}

/** Prints the samples and gives their median. */
double report(const char *mode, const char *name, Samples us) {
    std::sort(us.begin(), us.end());
    const double median = us[us.size() / 2];
    std::printf("%s %s: median %.1f p99 %.1f worst %.1f rounds %zu\n", mode, name, median,
                us[us.size() * 99 / 100], us.back(), us.size());
    return median;
}

/** Times save, restore and digest, each round one tick further. A save of changes starts from
 *  buffers that hold older ticks, as in the ring of a rollback. */
double time_round_trips(uint64_t &tick, int rounds, bool changes) {
    constexpr size_t kSlots = 8;
    guest_watch(changes);
    std::vector<Block> slots(kSlots);
    for (Block &slot : slots) {
        run_ticks(tick, 1);
        slot.save();
        (void)digest();
    }
    Samples saves, restores, digests, trips;
    for (int i = 0; i < rounds; ++i) {
        Block &slot = slots[static_cast<size_t>(i) % kSlots];
        run_ticks(tick, 1);
        double trip = timed(saves, [&] { slot.save(); });
        trip += timed(digests, [] { (void)digest(); });
        const uint64_t saved = digest();
        run_ticks(tick, 1);
        trip += timed(restores, [&] { slot.restore(); });
        trips.push_back(trip);
        assert(digest() == saved);
    }
    guest_watch(false);
    const char *mode = changes ? "changes" : "whole";
    report(mode, "save_us", saves);
    report(mode, "restore_us", restores);
    report(mode, "hash_us", digests);
    return report(mode, "round_trip_us", trips);
}

/** Times a correction of eight ticks as the ring runs one: a restore, then each tick with its save
 *  and its digest. The ragdolls step in it. The program of the test rests, so the cost of the code
 *  of a real game comes on top. */
double time_corrections(uint64_t &tick, int rounds) {
    constexpr size_t kDepth = 8;
    guest_watch(true);
    std::vector<Block> slots(kDepth);
    const auto one_tick = [&](Block &slot) {
        run_ticks(tick, 1);
        slot.save();
        (void)digest();
    };
    for (Block &slot : slots) {
        one_tick(slot);
    }
    Samples all;
    for (int i = 0; i < rounds; ++i) {
        timed(all, [&] {
            const size_t oldest = static_cast<size_t>(i) % kDepth;
            slots[oldest].restore();
            for (size_t step = 1; step <= kDepth; ++step) {
                one_tick(slots[(oldest + step) % kDepth]);
            }
        });
    }
    guest_watch(false);
    return report("changes", "eight_ticks_us", all);
}

/** Times everything. A build with optimization has to fit both a whole round trip and a correction
 *  of eight ticks into one tick. */
void time_the_state(uint64_t &tick, int rounds) {
    Block block;
    block.save();
    std::printf("state_bytes %zu body_bytes %zu ragdolls %zu tick_us %.1f\n", block.size,
                body_bytes(), bodies::count(), kTickUs);
    // The corrections come first, while the bodies still fall and cost the most.
    const double correction = time_corrections(tick, rounds);
    const double whole = time_round_trips(tick, rounds, false);
    const double changes = time_round_trips(tick, rounds, true);
    CHECK(kSlowBuild || std::max({correction, whole, changes}) < kTickUs);
}

/** Ends the program, which never returns by itself. */
struct Finished {};
} // namespace

int main(int argc, char **argv) {
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 0;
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
            uint64_t tick = 0;
            everyone_falls(tick);
            a_round_trip_is_exact(tick);
            if (rounds > 0) {
                time_the_state(tick, rounds);
            }
            bodies::stop();
            throw Finished{};
        });
        assert(false && "the program returned");
    } catch (const Finished &) {
        std::printf("guest rollback: every check passed\n");
    }
    k_shutdown();
    return test_finish();
}
