// SPDX-License-Identifier: GPL-3.0-or-later
// Saves, loads and steps a whole guest. The guest is a small program of real MIPS code. It runs on
// the real interpreter and kernel: a main thread that mixes the pads into memory, a worker that
// waits on a semaphore, and a vertical blank handler that signals it. The disc image is on the
// fake disk. Each process boots the guest and runs one share of the cases.
#include "boot/game_sim.h"
#include "client/snd_public.h"
#include "dfs_check.h"
#include "ee/ee_state.h"
#include "ee/guest_state.h"
#include "ee/kernel_state.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "fakes/guest_image.h"
#include "fakes/guest_program.h"
#include "fakes/mapped_bytes.h"
#include "g_r5900_interp.h"
#include "gs/gs_state.h"
#include "iop/cd.h"
#include "shim.h"
#include "sys/sys_public.h"
#include "sys/sys_watch.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace dfs::test;
using dfs::guest::StateResult;

namespace {
/** Room for a whole guest state, filled with one byte. */
class Room {
  public:
    explicit Room(uint8_t fill = 0) : bytes_(kGuestStateBytes, fill) {}
    uint8_t *begin() {
        return bytes_.data();
    }
    uint8_t *end() {
        return bytes_.data() + bytes_.size();
    }
    GuestImage image() const {
        return image_of({bytes_.data(), bytes_.size()});
    }

  private:
    MappedBytes bytes_;
};

/** The command of a player in a tick, different for each of both. */
MoTechMoveCmd command(uint64_t tick, unsigned player) {
    PadInput pad;
    pad.buttons = static_cast<uint16_t>((tick * 37 + player * 5) & 0xFFFF);
    pad.axes[2] = static_cast<uint8_t>(tick * 11 + player);
    pad.look.yaw = static_cast<int32_t>(tick * 1000003);
    return dfs::sim::command_of(pad, tick);
}

void run_ticks(uint64_t from, uint64_t count) {
    const auto &ops = dfs::sim::ops();
    for (uint64_t tick = from; tick < from + count; ++tick) {
        MoTechMoveCmd cmds[MOTECH_PARTICIPANT_MAX]{};
        cmds[0] = command(tick, 0);
        cmds[1] = command(tick, 1);
        const MoTechSimInput input{tick, 3, cmds};
        assert(ops.step_world(ops.self, &input) == MOTECH_OK);
    }
    dfs::sim::check();
}

void a_command_keeps_the_pad() {
    for (int value = 0; value < 256; ++value) {
        PadInput pad;
        pad.buttons = static_cast<uint16_t>(value * 257);
        std::fill_n(pad.axes, kStickAxisCount, static_cast<uint8_t>(value));
        pad.look = {value * -0x00708090, value * 0x00010203};
        const PadInput back = dfs::sim::pad_of(dfs::sim::command_of(pad, 1));
        assert(back.buttons == pad.buttons && back.look == pad.look &&
               std::equal(pad.axes, pad.axes + kStickAxisCount, back.axes));
    }
}

/** Saves the whole guest. */
void save(Room &room) {
    assert(guest_save(room) == StateResult::Ok);
}

/** A copy gives the bytes of its source and writes nothing where both sides are zero. */
void a_copy_leaves_blank_units() {
    constexpr size_t kBlock = dfs::sys::kWatchBlockBytes, kUnit = dfs::guest::kBlankUnit;
    dfs::sys::WatchedMemory to(3 * kBlock);
    std::vector<uint8_t> from(to.bytes().size());
    std::vector<uint32_t> written;
    to.data()[2 * kBlock + 1] = 7; // the copy has to take this back
    from[kBlock + kUnit - 1] = 9;
    to.watch(true);
    dfs::guest::copy_used(to.bytes(), from);
    assert(std::equal(from.begin(), from.end(), to.data()));
    to.collect(written);
    assert((written == std::vector<uint32_t>{1, 2}));
    // A clear of a part that ends inside a unit stops at its end.
    std::fill_n(from.begin(), 2 * kUnit, uint8_t{5});
    dfs::guest::clear_used(std::span(from).subspan(1, kUnit + 1));
    assert(from[0] == 5 && from[1] == 0 && from[kUnit + 1] == 0 && from[kUnit + 2] == 5);
    to.watch(false);
}

/** Going back and running the same commands gives the same digest. */
void a_load_replays(uint64_t &tick) {
    guest_watch(true);
    run_ticks(tick, 4);
    tick += 4;
    assert(k_flat());
    const U wakes = get(kWakes);
    assert(wakes > 0 && get(kMixed) != 0);
    Room start;
    save(start);
    const uint64_t hash = guest_hash();
    run_ticks(tick, 6);
    assert(get(kWakes) > wakes);
    const uint64_t ahead = guest_hash();
    assert(ahead != hash);
    assert(guest_load(start) == StateResult::Ok);
    assert(guest_hash() == hash && get(kWakes) == wakes);
    run_ticks(tick, 6);
    assert(guest_hash() == ahead);
    guest_watch(false);
}

/** Going back and running other commands gives another digest. */
void other_commands_after_a_load_differ(uint64_t &tick) {
    guest_watch(true);
    run_ticks(tick, 4);
    tick += 4;
    Room start;
    save(start);
    run_ticks(tick, 6);
    const uint64_t ahead = guest_hash();
    assert(guest_load(start) == StateResult::Ok);
    run_ticks(tick + 1, 6);
    assert(guest_hash() != ahead);
    guest_watch(false);
}

/** A replay ends on the same bytes. */
void a_replay_has_the_same_bytes(uint64_t &tick) {
    TableRoom tables;
    run_ticks(tick, 2);
    tick += 2;
    Room start;
    save(start);
    run_ticks(tick, 3);
    Room first;
    save(first);
    assert(!same_image(first.image(), start.image()));
    assert(guest_load(start) == StateResult::Ok);
    run_ticks(tick, 3);
    assert(same_image(first.image(), tables.now()));
}

/** Interrupts that the program never enables, so that a pending one runs no handler. */
constexpr int kSavedInterrupt = 5, kLaterInterrupt = 6;

/** A load puts back what the live guest holds otherwise. The resting program stands the same at
 * every field boundary, so a value that a load leaves out would equal the saved one. Each value is
 * therefore changed between the save and the load. */
void a_load_puts_back_what_differs(uint64_t &tick) {
    run_ticks(tick, 2);
    tick += 2;
    k_intc_raise(kSavedInterrupt);
    k_dmac_raise(kSavedInterrupt);
    Room start;
    save(start);
    // A load may build the tables anew, so each value is looked up again after it.
    const auto main_pc = []() -> uint32_t & { return kern::g_threads.at(1)->ctx->pc; };
    const auto worker = []() -> kern::Thread & { return *kern::g_threads.at(2); };
    const auto count = []() -> int & { return kern::g_semas.at(1).count; };
    uint64_t &timer_start = ee_state::g_timers[0].start;
    const uint32_t saved_pc = main_pc();
    const uint64_t saved_timer_start = timer_start;
    const int saved_count = count(), saved_state = worker().state, saved_wait = worker().wait_sema;
    main_pc() += sizeof(U);
    ++timer_start;
    ++count();
    worker().state = kern::T_SUSPEND;
    worker().wait_sema = 0;
    k_intc_raise(kLaterInterrupt);
    k_dmac_raise(kLaterInterrupt);
    assert(guest_load(start) == StateResult::Ok);
    assert(main_pc() == saved_pc);
    assert(timer_start == saved_timer_start);
    assert(count() == saved_count);
    assert(worker().state == saved_state && worker().wait_sema == saved_wait);
    // The pending interrupts have no reader, so the tables of a new save show them.
    TableRoom tables;
    assert(same_image(start.image(), tables.now()));
}

/** A full save has every byte of the guest, whatever its buffer held. A buffer of a wrong size,
 * version or length changes nothing. */
void a_bad_state_changes_nothing() {
    Room state(0xA5);
    TableRoom tables;
    guest_watch(true);
    assert(guest_save(state) == StateResult::Ok && same_image(state.image(), tables.now()));
    const uint64_t hash = guest_hash();
    // A save checks the size first, so the start of the same room is a buffer too small.
    const std::span<uint8_t> small(state.begin(), kGuestStateBytes - 1);
    assert(guest_save(small) == StateResult::TooSmall);
    uint8_t *const bytes = state.begin();
    ++bytes[0];
    assert(guest_load(state) == StateResult::WrongVersion && guest_hash() == hash);
    --bytes[0];
    bytes[10] = 0xFF;
    assert(guest_load(state) == StateResult::WrongSize && guest_hash() == hash);
    guest_watch(false);
}

/** The state parts of the game go through the one save, restore and hash of MoTech. */
void the_state_set_replays(uint64_t &tick) {
    const MoTechStateSet &set = dfs::sim::ops().state;
    assert(motech_state_check(&set) == MOTECH_OK && set.count == 1);
    guest_watch(true);
    const MappedBytes block(motech_state_bytes(&set));
    size_t size = 0;
    MoTechStateHash before{}, ahead{}, back{};
    assert(motech_state_save(&set, block.data(), block.size(), &size) == MOTECH_OK);
    assert(motech_state_hash(&set, &before) == MOTECH_OK);
    run_ticks(tick, 5);
    assert(motech_state_hash(&set, &ahead) == MOTECH_OK && ahead.total != before.total);
    assert(motech_state_restore(&set, block.data(), size) == MOTECH_OK);
    assert(motech_state_hash(&set, &back) == MOTECH_OK && back.total == before.total);
    run_ticks(tick, 5);
    assert(motech_state_hash(&set, &back) == MOTECH_OK && back.total == ahead.total);
    assert(motech_state_restore(&set, block.data(), size - 16) == MOTECH_ERR_FORMAT);
    tick += 5;
    guest_watch(false);
}

/** The digest that MoTech makes of the whole state set now. */
uint64_t set_digest() {
    MoTechStateHash hash{};
    assert(motech_state_hash(&dfs::sim::ops().state, &hash) == MOTECH_OK);
    return hash.total;
}

/** A MoTech ring that learns the commands of the second player late ends where a straight run does.
 */
void a_ring_corrects_a_guess(uint64_t &tick) {
    constexpr uint64_t kTicks = 3, kLate = 1;
    Room start;
    guest_watch(true);
    assert(guest_save_changed(start) == StateResult::Ok);
    run_ticks(tick, kTicks);
    const uint64_t straight = set_digest();
    // Only what the run changed goes back, as in a match.
    assert(guest_load_changed(start) == StateResult::Ok);

    MoTechRollbackConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechRollbackConfig);
    config.tier = MOTECH_SIM_TIER_ROLLBACK;
    config.authority = 1;
    config.tick_rate = {60000, 1001 * MOTECH_NS_PER_SECOND};
    config.sim = &dfs::sim::ops();
    // A command that is one tick late needs no more than one tick run again.
    config.history_ticks = 2;
    config.resim_ticks = 1;
    MoTechRollback *ring = nullptr;
    assert(motech_rollback_create(&config, &ring) == MOTECH_OK);
    assert(motech_rollback_reset(ring, tick) == MOTECH_OK);
    assert(motech_rollback_set_participants(ring, 3, 1) == MOTECH_OK);
    for (uint64_t at = tick; at < tick + kTicks + kLate; ++at) {
        if (at < tick + kTicks) {
            const auto mine = command(at, 0);
            assert(motech_rollback_store(ring, 0, at, &mine) == MOTECH_OK);
        }
        if (at >= tick + kLate) {
            const auto other = command(at - kLate, 1);
            assert(motech_rollback_store(ring, 1, at - kLate, &other) == MOTECH_OK);
        }
        if (at < tick + kTicks) {
            assert(motech_rollback_advance(ring) == 1);
        }
    }
    // One more step corrects the last guesses before it runs, and its commands are all known.
    for (unsigned player = 0; player < 2; ++player) {
        const auto last = command(tick + kTicks, player);
        assert(motech_rollback_store(ring, static_cast<MoTechParticipantId>(player), tick + kTicks,
                                     &last) == MOTECH_OK);
    }
    assert(motech_rollback_advance(ring) == 1);
    dfs::sim::check();
    uint64_t confirmed = 0;
    assert(motech_rollback_hash(ring, tick + kTicks - 1, &confirmed) == MOTECH_OK);
    assert(confirmed == straight);
    MoTechRollbackStats stats{};
    stats.table = MOTECH_TABLE_HEADER(MoTechRollbackStats);
    assert(motech_rollback_stats(ring, &stats) == MOTECH_OK && stats.resimulated > 0);
    std::printf("ring: %llu steps, %llu run again\n", static_cast<unsigned long long>(stats.steps),
                static_cast<unsigned long long>(stats.resimulated));
    motech_rollback_destroy(ring);
    guest_watch(false);
    tick += kTicks + 1;
}

/** The first block behind the code and the stacks of the program. */
constexpr U kFreeBlock = 33;

/** Writes all over the guest the ways the program does: its own stores, the stores of the raster
 * into the picture memory and by the sound chip. Block edges and writes across them are among the
 * places. */
void scribble(std::mt19937 &source, unsigned writes) {
    constexpr U kBlock = dfs::sys::kWatchBlockBytes;
    const auto random = [&source] { return static_cast<U>(source()); };
    for (unsigned i = 0; i < writes; ++i) {
        // The code is in the block before, and a write may reach into the block behind.
        const U block = kFreeBlock + random() % (PS2_RAM_SIZE / kBlock - kFreeBlock - 1);
        const U places[] = {0, kBlock - 4, kBlock - 2, random() % (kBlock - 4)};
        put(g_ram, block * kBlock + places[random() % 4], random());
    }
    // The watch protects the memory, which holds for every thread alike.
    for (unsigned i = 0; i < writes / 4; ++i) {
        gs_vram[random() % kGsVramWords] = random();
    }
    const U sound = random();
    sound_spu_write(random() % (2u << 20), &sound, sizeof sound);
}

/** The ticks and the slots of a rotating ring of saves. */
constexpr unsigned kRingTicks = 3, kRingSlots = 2;

/** Runs one tick of the ring and writes over the guest. */
void ring_tick(uint64_t &tick, std::mt19937 &random) {
    run_ticks(tick++, 1);
    scribble(random, 1 + static_cast<unsigned>(random() % 200));
}

/** The save of one tick of a rotating ring has the bytes of a full save. A case for every tick in
 * one process does not fit the CPU budget, so each tick is a case of its own that runs the ring up
 * to it. */
void a_save_of_changes_misses_nothing(uint64_t &tick, unsigned checked) {
    std::mt19937 random(20);
    // A save that is the first into its slot starts from a dirty one, so a byte it leaves out
    // shows.
    Room slot(checked < kRingSlots ? 0xA5 : 0);
    TableRoom other; // no one reads the memories of the other slot
    guest_watch(true);
    for (unsigned i = 0; i <= checked; ++i) {
        ring_tick(tick, random);
        const bool is_checked = i % kRingSlots == checked % kRingSlots;
        const std::span<uint8_t> turn = is_checked ? std::span(slot) : std::span(other);
        assert(guest_save_changed(turn) == StateResult::Ok);
    }
    // The other slot has had its turn, so it takes the tables of the guest.
    assert(same_image(slot.image(), other.now()));
    guest_watch(false);
}

/** The slot of the ring that is loaded: the one of the last tick or the one of the tick before. */
constexpr size_t kLoadedSlot = 0;

/** A slot of a rotating ring that is loaded leaves the guest with the bytes it holds. */
void a_load_of_changes_misses_nothing(uint64_t &tick) {
    std::mt19937 random(20);
    Room back;
    TableRoom other; // it is never loaded, so no one reads its memories
    guest_watch(true);
    for (unsigned i = 0; i < kRingTicks; ++i) {
        ring_tick(tick, random);
        const bool is_loaded = i % kRingSlots == kLoadedSlot;
        const std::span<uint8_t> turn = is_loaded ? std::span(back) : std::span(other);
        assert(guest_save_changed(turn) == StateResult::Ok);
    }
    scribble(random, 50);
    assert(guest_load_changed(back) == StateResult::Ok);
    assert(same_image(back.image(), other.now()));
    guest_watch(false);
}

/** The digest of the changes is the digest of everything. */
void both_digests_agree(uint64_t &tick) {
    std::mt19937 random(21);
    guest_watch(true);
    (void)guest_hash();
    run_ticks(tick++, 1);
    scribble(random, 100);
    const uint64_t watched = guest_hash();
    guest_watch(false);
    assert(guest_hash() == watched);
}

/** Saves a slot and then another one a tick later, and then someone else writes the first. */
void write_over_a_slot(uint64_t &tick, std::span<uint8_t> slot, std::span<uint8_t> other) {
    guest_watch(true);
    assert(guest_save_changed(slot) == StateResult::Ok);
    run_ticks(tick++, 1);
    assert(guest_save_changed(other) == StateResult::Ok);
    dfs::guest::clear_used(slot);
}

/** A load of a buffer that someone else wrote is refused and changes nothing. */
void a_refused_load_changes_nothing(uint64_t &tick) {
    TableRoom slot; // it is refused before anyone reads its memories
    Room other;
    write_over_a_slot(tick, slot, other);
    assert(guest_load_changed(slot) == StateResult::WrongSize);
    // The refused buffer takes the tables of the guest.
    assert(same_image(other.image(), slot.now()));
    guest_watch(false);
}

/** A save into a buffer that someone else wrote fills it whole. */
void a_foreign_buffer_is_filled_whole(uint64_t &tick) {
    Room slot;
    TableRoom other; // no one reads its memories
    write_over_a_slot(tick, slot, other);
    assert(guest_save_changed(slot) == StateResult::Ok);
    // The later slot has had its turn, so it takes the tables of the guest.
    assert(same_image(slot.image(), other.now()));
    guest_watch(false);
}

/** Where the disc read of the cases below lands, inside the watched memory. */
constexpr U kInto = 0x900000 + 100;

/** Saves two slots, reads the disc image into memory and saves the second slot again. */
void read_the_disc_between_saves(uint64_t &tick, std::span<uint8_t> before,
                                 std::span<uint8_t> slot) {
    const std::string content(300 * 2048, 'd');
    fake_disk().put("/disc.iso", content);
    assert(cd_open("/disc.iso"));
    guest_watch(true);
    run_ticks(tick++, 1);
    g_ram[kInto] = 1;
    assert(guest_save_changed(before) == StateResult::Ok);
    assert(guest_save_changed(slot) == StateResult::Ok);
    assert(cd_read_sectors(0, 300, g_ram + kInto) == 300);
    assert(g_ram[kInto] == 'd' && g_ram[kInto + content.size() - 1] == 'd');
    assert(guest_save_changed(slot) == StateResult::Ok);
}

/** A load of the slot from before a read of the disc image takes the read back. */
void a_load_undoes_a_disc_read(uint64_t &tick) {
    Room before;
    TableRoom slot; // no one reads its memories
    read_the_disc_between_saves(tick, before, slot);
    assert(!same_image(before.image(), slot.now()));
    assert(guest_load_changed(before) == StateResult::Ok && g_ram[kInto] == 1);
    guest_watch(false);
}

/** A read of the disc image by the system reaches watched memory and counts as a change. */
void a_disc_read_counts(uint64_t &tick) {
    TableRoom before; // no one reads its memories
    Room slot;
    read_the_disc_between_saves(tick, before, slot);
    // The slot from before the read has had its turn, so it takes the tables of the guest.
    assert(same_image(slot.image(), before.now()));
    guest_watch(false);
}

/** The fields each replay runs. */
constexpr uint64_t kFields = 6;

/** Fields replayed from a save of changes end on the same digest. The bytes are a case of their
 * own, since both checks in one process do not fit the CPU budget. */
void fields_replay_the_digests(uint64_t &tick) {
    Room start;
    guest_watch(true);
    run_ticks(tick++, 1);
    assert(guest_save_changed(start) == StateResult::Ok);
    std::vector<uint64_t> digests;
    for (uint64_t i = 0; i < kFields; ++i) {
        run_ticks(tick + i, 1);
        digests.push_back(guest_hash());
    }
    assert(guest_load_changed(start) == StateResult::Ok);
    for (uint64_t i = 0; i < kFields; ++i) {
        run_ticks(tick + i, 1);
        assert(guest_hash() == digests[i]);
    }
    tick += kFields;
    guest_watch(false);
}

/** Fields replayed from a save of changes end on the same bytes. */
void fields_replay_the_bytes(uint64_t &tick) {
    Room start;
    TableRoom tables;
    guest_watch(true);
    run_ticks(tick++, 1);
    assert(guest_save_changed(start) == StateResult::Ok);
    for (uint64_t i = 0; i < kFields; ++i) {
        run_ticks(tick + i, 1);
    }
    Room first;
    save(first);
    assert(guest_load_changed(start) == StateResult::Ok);
    for (uint64_t i = 0; i < kFields; ++i) {
        run_ticks(tick + i, 1);
    }
    assert(same_image(first.image(), tables.now()));
    tick += kFields;
    guest_watch(false);
}

/** Ends the program, which never returns by itself. */
struct Finished {};
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup group(argc, argv);
    auto &diag = dfs::sys::fake_diagnostics();
    diag.native_promote = false;
    diag.realtime = false;
    diag.headless = true;
    group.run("a command keeps the pad", a_command_keeps_the_pad);
    const dfs::sys::WatchedMemory ram(PS2_RAM_SIZE);
    load_program(ram.data(), true);
    k_set_core({r5900_interpret, r5900_resume});
    shim_set_limit(UINT64_MAX);
    k_init();
    gs_init();
    pad_script("");
    auto game = GetGameAPI(shim_imports());
    assert(game);
    try {
        (void)game->boot(ram.data(), kBase, [&] {
            open_pad(0, kPadBuffer);
            open_pad(1, kSecondPad);
            map_guest_memories();
            uint64_t tick = 0;
            group.run("a load replays", [&] { a_load_replays(tick); });
            group.run("other commands after a load differ",
                      [&] { other_commands_after_a_load_differ(tick); });
            group.run("a replay has the same bytes", [&] { a_replay_has_the_same_bytes(tick); });
            group.run("a load puts back what differs",
                      [&] { a_load_puts_back_what_differs(tick); });
            group.run("a bad state changes nothing", a_bad_state_changes_nothing);
            group.run("the state set replays", [&] { the_state_set_replays(tick); });
            group.run("a ring corrects a guess", [&] { a_ring_corrects_a_guess(tick); });
            group.run("the first save of changes misses nothing",
                      [&] { a_save_of_changes_misses_nothing(tick, 0); });
            group.run("a second slot misses nothing",
                      [&] { a_save_of_changes_misses_nothing(tick, 1); });
            group.run("a save over an older one misses nothing",
                      [&] { a_save_of_changes_misses_nothing(tick, 2); });
            group.run("a load of changes misses nothing",
                      [&] { a_load_of_changes_misses_nothing(tick); });
            group.run("both digests agree", [&] { both_digests_agree(tick); });
            group.run("a refused load changes nothing",
                      [&] { a_refused_load_changes_nothing(tick); });
            group.run("a foreign buffer is filled whole",
                      [&] { a_foreign_buffer_is_filled_whole(tick); });
            group.run("a load undoes a disc read", [&] { a_load_undoes_a_disc_read(tick); });
            group.run("a disc read counts", [&] { a_disc_read_counts(tick); });
            group.run("fields replay the digests", [&] { fields_replay_the_digests(tick); });
            group.run("fields replay the bytes", [&] { fields_replay_the_bytes(tick); });
            group.run("a copy leaves blank units", a_copy_leaves_blank_units);
            throw Finished{};
        });
        assert(false && "the program returned");
    } catch (const Finished &) {
        std::printf("guest state: every check passed\n");
    }
    k_shutdown();
    return test_finish();
}
