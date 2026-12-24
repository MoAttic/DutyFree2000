// SPDX-License-Identifier: GPL-3.0-or-later
// Saves, loads and steps a whole guest. The guest is a small program of real MIPS code. It runs on
// the real interpreter and kernel: a main thread that mixes the pads into memory, a worker that
// waits on a semaphore, and a vertical blank handler that signals it. The program needs no disc.
#include "boot/game_sim.h"
#include "client/snd_public.h"
#include "ee/guest_state.h"
#include "fakes/fake_diagnostics.h"
#include "g_r5900_interp.h"
#include "gs/gs_state.h"
#include "iop/pad.h"
#include "shim.h"
#include "sys/sys_public.h"
#include "sys/sys_watch.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <vector>

extern PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[];

namespace {
using U = uint32_t;
using dfs::guest::StateResult;

constexpr U kBase = 0x200000, kWorker = kBase + 0x200, kHandler = kBase + 0x300;
constexpr U kCodeBytes = 0x400;
constexpr U kSemaBlock = 0x800, kThreadBlock = 0x840;
constexpr U kMixed = 0x900, kWakes = 0x904, kSeen = 0x908;
constexpr U kPadBuffer = 0x4000, kPadHalf = 0x80;

enum Reg : U {
    zero = 0,
    v0 = 2,
    v1 = 3,
    a0 = 4,
    a1 = 5,
    a2 = 6,
    a3 = 7,
    t0 = 8,
    t1 = 9,
    t2 = 10,
    s0 = 16,
    ra = 31
};
enum Call : U {
    kCreateSema = 1,
    kCreateThread,
    kStartThread,
    kAddHandler,
    kEnable,
    kWait,
    kSignal
};

constexpr U immediate(U op, U s, U t, U value) {
    return op << 26 | s << 21 | t << 16 | (value & 0xFFFF);
}
constexpr U special(U s, U t, U d, U shift, U fn) {
    return s << 21 | t << 16 | d << 11 | shift << 6 | fn;
}
constexpr U li(U t, U value) {
    return immediate(9, zero, t, value);
}
constexpr U lw(U t, U address) {
    return immediate(35, zero, t, address);
}
constexpr U sw(U t, U address) {
    return immediate(43, zero, t, address);
}
constexpr U addu(U d, U s, U t) {
    return special(s, t, d, 0, 33);
}
constexpr U exclusive_or(U d, U s, U t) {
    return special(s, t, d, 0, 38);
}
constexpr U shift_left(U d, U t, U by) {
    return special(0, t, d, by, 0);
}
constexpr U kSyscall = special(0, 0, 0, 0, 12), kReturn = special(ra, 0, 0, 0, 8), kNop = 0;

/** Writes a list of instructions and closes a loop over its tail. */
void assemble(uint8_t *ram, U at, std::vector<U> code, size_t loop_from) {
    if (loop_from < code.size()) {
        const auto back = static_cast<int>(loop_from) - static_cast<int>(code.size()) - 1;
        code.push_back(immediate(4, zero, zero, static_cast<U>(back)));
        code.push_back(kNop);
    }
    std::memcpy(ram + at, code.data(), code.size() * sizeof(U));
}

void put(uint8_t *ram, U at, U value) {
    std::memcpy(ram + at, &value, sizeof value);
}
U get(U at) {
    U value;
    std::memcpy(&value, g_ram + at, sizeof value);
    return value;
}

void load_program(uint8_t *ram) {
    put(ram, kSemaBlock + 4, 100);
    put(ram, kThreadBlock + 4, kWorker);
    put(ram, kThreadBlock + 8, 0x10000);
    put(ram, kThreadBlock + 12, 0x4000);
    std::vector<U> main = {li(v1, kCreateSema),
                           li(a0, kSemaBlock),
                           kSyscall,
                           li(v1, kCreateThread),
                           li(a0, kThreadBlock),
                           kSyscall,
                           li(v1, kStartThread),
                           li(a0, 2),
                           li(a1, 0),
                           kSyscall,
                           li(v1, kAddHandler),
                           li(a0, 2),
                           immediate(15, 0, a1, kHandler >> 16),
                           immediate(13, a1, a1, kHandler & 0xFFFF),
                           li(a2, 0),
                           li(a3, 0),
                           kSyscall,
                           li(v1, kEnable),
                           li(a0, 2),
                           kSyscall};
    const size_t loop = main.size();
    main.insert(main.end(), {lw(t0, kPadBuffer), lw(t1, kPadBuffer + kPadHalf), addu(s0, s0, t0),
                             exclusive_or(s0, s0, t1), shift_left(t2, s0, 5), addu(s0, s0, t2),
                             sw(s0, kMixed)});
    assemble(ram, kBase, main, loop);
    assemble(ram, kWorker,
             {li(v1, kWait), li(a0, 1), kSyscall, lw(t0, kWakes), immediate(9, t0, t0, 1),
              sw(t0, kWakes), lw(t1, kMixed), sw(t1, kSeen)},
             0);
    std::vector<U> handler = {li(v1, kSignal), li(a0, 1), kSyscall, kReturn, kNop};
    const size_t none = handler.size();
    assemble(ram, kHandler, handler, none);
    std::fill_n(g_ps2RecompiledFunctionTable, kCodeBytes / sizeof(U), r5900_interpret);
    const char *names[] = {"CreateSema", "CreateThread", "StartThread", "AddIntcHandler",
                           "EnableIntc", "WaitSema",     "iSignalSema"};
    int number = kCreateSema;
    for (const char *name : names) {
        shim_syscall(number++, name);
    }
}

/** Opens a pad port the way the pad library of a program does. */
void open_port(U port, U slot, U buffer) {
    constexpr U request = 0xA00;
    put(g_ram, request, 1);
    put(g_ram, request + 4, port);
    put(g_ram, request + 8, slot);
    put(g_ram, request + 16, buffer);
    assert(pad_serve({0x80000100, 1, request, 0x80, request, 0x80}));
}

/** The command of a player in a tick, different for each of both. */
MoTechMoveCmd command(uint64_t tick, unsigned player) {
    PadInput pad;
    pad.buttons = static_cast<uint16_t>((tick * 37 + player * 5) & 0xFFFF);
    pad.axes[2] = static_cast<uint8_t>(tick * 11 + player);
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
        const PadInput back = dfs::sim::pad_of(dfs::sim::command_of(pad, 1));
        assert(back.buttons == pad.buttons &&
               std::equal(pad.axes, pad.axes + kStickAxisCount, back.axes));
    }
}

/** Going back and running the same commands gives the same bytes. Other commands do not. */
void a_load_replays(uint64_t &tick) {
    std::vector<uint8_t> start(kGuestStateBytes), first(kGuestStateBytes), second(kGuestStateBytes);
    run_ticks(tick, 4);
    tick += 4;
    assert(k_flat());
    const U wakes = get(kWakes);
    assert(wakes > 0 && get(kMixed) != 0);
    assert(guest_save(start) == StateResult::Ok);
    const uint64_t hash = guest_hash();
    run_ticks(tick, 6);
    assert(get(kWakes) > wakes);
    assert(guest_save(first) == StateResult::Ok);
    const uint64_t ahead = guest_hash();
    assert(ahead != hash);
    assert(guest_load(start) == StateResult::Ok);
    assert(guest_hash() == hash && get(kWakes) == wakes);
    run_ticks(tick, 6);
    assert(guest_hash() == ahead);
    assert(guest_save(second) == StateResult::Ok && first == second);
    assert(guest_load(start) == StateResult::Ok);
    run_ticks(tick + 1, 6);
    assert(guest_hash() != ahead);
    assert(guest_load(start) == StateResult::Ok);
}

void a_bad_state_changes_nothing() {
    std::vector<uint8_t> state(kGuestStateBytes);
    assert(guest_save(state) == StateResult::Ok);
    const uint64_t hash = guest_hash();
    std::vector<uint8_t> small(kGuestStateBytes - 1);
    assert(guest_save(small) == StateResult::TooSmall);
    ++state[0];
    assert(guest_load(state) == StateResult::WrongVersion && guest_hash() == hash);
    --state[0];
    state[10] = 0xFF;
    assert(guest_load(state) == StateResult::WrongSize && guest_hash() == hash);
}

/** A MoTech ring that learns the commands of the second player late ends where a straight run does.
 */
void a_ring_corrects_a_guess(uint64_t &tick) {
    constexpr uint64_t kTicks = 12, kLate = 5;
    std::vector<uint8_t> start(kGuestStateBytes);
    assert(guest_save(start) == StateResult::Ok);
    run_ticks(tick, kTicks);
    const uint64_t straight = guest_hash();
    assert(guest_load(start) == StateResult::Ok);

    MoTechRollbackConfig config{};
    config.table = MOTECH_TABLE_HEADER(MoTechRollbackConfig);
    config.tier = MOTECH_SIM_TIER_ROLLBACK;
    config.authority = 1;
    config.tick_rate = {60000, 1001 * MOTECH_NS_PER_SECOND};
    config.sim = &dfs::sim::ops();
    config.history_ticks = 32;
    config.resim_ticks = 8;
    guest_watch(true);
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

/** Writes all over the guest the ways the program does: from this thread, from the raster thread
 * and by the sound chip. Block edges and writes across them are among the places. */
void scribble(std::mt19937 &source, unsigned writes) {
    constexpr U kBlock = dfs::sys::kWatchBlockBytes;
    const auto random = [&source] { return static_cast<U>(source()); };
    for (unsigned i = 0; i < writes; ++i) {
        // The code is in the block before, and a write may reach into the block behind.
        const U block = kFreeBlock + random() % (PS2_RAM_SIZE / kBlock - kFreeBlock - 1);
        const U places[] = {0, kBlock - 4, kBlock - 2, random() % (kBlock - 4)};
        put(g_ram, block * kBlock + places[random() % 4], random());
    }
    std::thread([&] {
        for (unsigned i = 0; i < writes / 4; ++i) {
            gs_vram[random() % kGsVramWords] = random();
        }
    }).join();
    const U sound = random();
    sound_spu_write(random() % (2u << 20), &sound, sizeof sound);
}

/** Every slot of a rotating ring has the bytes of a full save, on every tick and after every load.
 */
void changes_miss_nothing(uint64_t &tick) {
    constexpr size_t kSlots = 9;
    constexpr uint64_t kTicks = 60;
    std::mt19937 random(20);
    std::vector<std::vector<uint8_t>> slots(kSlots, std::vector<uint8_t>(kGuestStateBytes, 0xA5));
    std::vector<uint8_t> full(kGuestStateBytes);
    guest_watch(true);
    for (uint64_t i = 0; i < kTicks; ++i) {
        run_ticks(tick++, 1);
        scribble(random, 1 + static_cast<unsigned>(random() % 200));
        auto &slot = slots[i % kSlots];
        assert(guest_save_changed(slot) == StateResult::Ok);
        assert(guest_save(full) == StateResult::Ok && slot == full);
        if (i >= kSlots && i % 4 == 0) {
            auto &back = slots[random() % kSlots];
            scribble(random, 50);
            assert(guest_load_changed(back) == StateResult::Ok);
            assert(guest_save(full) == StateResult::Ok && back == full);
        }
    }
    // The digest of the changes is the digest of everything.
    const uint64_t watched = guest_hash();
    guest_watch(false);
    assert(guest_hash() == watched);
}

/** A buffer that someone else wrote is never trusted. */
void a_foreign_buffer_is_filled_whole(uint64_t &tick) {
    std::vector<uint8_t> slot(kGuestStateBytes), other(kGuestStateBytes), full(kGuestStateBytes);
    guest_watch(true);
    assert(guest_save_changed(slot) == StateResult::Ok);
    run_ticks(tick++, 1);
    assert(guest_save_changed(other) == StateResult::Ok);
    std::fill(slot.begin(), slot.end(), uint8_t{0});
    assert(guest_load_changed(slot) == StateResult::WrongSize);
    assert(guest_save(full) == StateResult::Ok && full == other);
    assert(guest_save_changed(slot) == StateResult::Ok && slot == full);
    guest_watch(false);
}

/** A file read by the system reaches watched memory and counts as a change. */
void a_disc_read_counts(uint64_t &tick) {
    const auto dir = std::filesystem::temp_directory_path() / "df-guest-state-disc";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::vector<char> content(300 * 2048, 'd');
    std::ofstream(dir / "DATA.BIN", std::ios::binary).write(content.data(), std::ssize(content));
    assert(cd_open(dir.string().c_str()));
    uint32_t size = 0, lsn = 0;
    assert(cd_find_file("DATA.BIN", &size, &lsn, nullptr) && size == content.size());
    constexpr U kInto = 0x900000 + 100;
    std::vector<uint8_t> before(kGuestStateBytes), slot(kGuestStateBytes), full(kGuestStateBytes);
    guest_watch(true);
    run_ticks(tick++, 1);
    g_ram[kInto] = 1;
    assert(guest_save_changed(before) == StateResult::Ok);
    slot = before;
    assert(guest_save_changed(slot) == StateResult::Ok);
    assert(cd_read_sectors(lsn, 300, g_ram + kInto) == 300);
    assert(g_ram[kInto] == 'd' && g_ram[kInto + content.size() - 1] == 'd');
    assert(guest_save_changed(slot) == StateResult::Ok);
    assert(guest_save(full) == StateResult::Ok && slot == full && slot != before);
    assert(guest_load_changed(before) == StateResult::Ok && g_ram[kInto] == 1);
    guest_watch(false);
    std::filesystem::remove_all(dir);
}

/** Sixty fields replayed from a save of changes end on the same digest and the same bytes. */
void sixty_fields_replay(uint64_t &tick) {
    constexpr uint64_t kFields = 60;
    std::vector<uint8_t> start(kGuestStateBytes), first(kGuestStateBytes), second(kGuestStateBytes);
    guest_watch(true);
    run_ticks(tick++, 1);
    assert(guest_save_changed(start) == StateResult::Ok);
    std::vector<uint64_t> digests;
    for (uint64_t i = 0; i < kFields; ++i) {
        run_ticks(tick + i, 1);
        digests.push_back(guest_hash());
    }
    assert(guest_save(first) == StateResult::Ok);
    assert(guest_load_changed(start) == StateResult::Ok);
    for (uint64_t i = 0; i < kFields; ++i) {
        run_ticks(tick + i, 1);
        assert(guest_hash() == digests[i]);
    }
    assert(guest_save(second) == StateResult::Ok && first == second);
    tick += kFields;
    guest_watch(false);
    std::printf("replay: %llu fields, every digest equal\n",
                static_cast<unsigned long long>(kFields));
}

/** Prints the median, the 99th percentile and the worst of the samples in milliseconds. */
void report(const char *name, std::vector<uint64_t> ns) {
    std::sort(ns.begin(), ns.end());
    constexpr double kNsPerMs = 1e6;
    std::printf("%s: median %.3f ms, p99 %.3f ms, worst %.3f ms, %zu rounds\n", name,
                double(ns[ns.size() / 2]) / kNsPerMs, double(ns[ns.size() * 99 / 100]) / kNsPerMs,
                double(ns.back()) / kNsPerMs, ns.size());
}

/** Times whole rounds, each one field further so that no round saves the state before it. */
void time_the_state(uint64_t &tick, int rounds) {
    std::vector<uint8_t> state(kGuestStateBytes);
    std::vector<uint64_t> saves, loads, hashes, fields;
    for (int i = 0; i < rounds; ++i) {
        const uint64_t a = dfs::sys::monotonic_ns();
        run_ticks(tick++, 1);
        const uint64_t b = dfs::sys::monotonic_ns();
        assert(guest_save(state) == StateResult::Ok);
        const uint64_t c = dfs::sys::monotonic_ns();
        assert(guest_load(state) == StateResult::Ok);
        const uint64_t d = dfs::sys::monotonic_ns();
        (void)guest_hash();
        fields.push_back(b - a);
        saves.push_back(c - b);
        loads.push_back(d - c);
        hashes.push_back(dfs::sys::monotonic_ns() - d);
    }
    std::printf("state: %zu bytes\n", kGuestStateBytes);
    report("save", saves);
    report("load", loads);
    report("hash", hashes);
    report("one field of the test program", fields);
}

/** Writes one word into each of several blocks of main memory, evenly spread, and gives the time.
 */
uint64_t dirty(unsigned blocks, U value) {
    constexpr U kAll = PS2_RAM_SIZE / dfs::sys::kWatchBlockBytes - kFreeBlock;
    const uint64_t start = dfs::sys::monotonic_ns();
    for (unsigned i = 0; i < blocks; ++i) {
        put(g_ram,
            (kFreeBlock + i * kAll / blocks) * static_cast<U>(dfs::sys::kWatchBlockBytes) + 64,
            value);
    }
    return dfs::sys::monotonic_ns() - start;
}

/** Times the saves of changes and a correction of eight ticks, as the ring of MoTech runs one: one
 *  load, then for each tick its field, a save and a digest. Only the time of the state counts. */
void time_the_changes(uint64_t &tick, int rounds, unsigned blocks) {
    constexpr size_t kDepth = 8;
    std::vector<std::vector<uint8_t>> slots(kDepth, std::vector<uint8_t>(kGuestStateBytes));
    std::vector<uint64_t> saves, loads, hashes, faults, corrections, with_digests;
    guest_watch(true);
    const auto timed = [](std::vector<uint64_t> &into, auto action) {
        const uint64_t start = dfs::sys::monotonic_ns();
        action();
        into.push_back(dfs::sys::monotonic_ns() - start);
        return into.back();
    };
    const auto one_tick = [&](size_t slot, uint64_t &state_ns, uint64_t &digest_ns) {
        run_ticks(tick++, 1);
        faults.push_back(dirty(blocks, static_cast<U>(tick)));
        state_ns += faults.back();
        state_ns +=
            timed(saves, [&] { assert(guest_save_changed(slots[slot]) == StateResult::Ok); });
        digest_ns += timed(hashes, [&] { (void)guest_hash(); });
    };
    uint64_t unused = 0;
    for (size_t i = 0; i < 2 * kDepth; ++i) {
        one_tick(i % kDepth, unused, unused);
    }
    saves.clear(), hashes.clear(), faults.clear();
    for (int i = 0; i < rounds; ++i) {
        uint64_t state_ns = 0, digest_ns = 0;
        const size_t oldest = static_cast<size_t>(i) % kDepth;
        state_ns +=
            timed(loads, [&] { assert(guest_load_changed(slots[oldest]) == StateResult::Ok); });
        for (size_t step = 0; step < kDepth; ++step) {
            one_tick((oldest + step) % kDepth, state_ns, digest_ns);
        }
        corrections.push_back(state_ns);
        with_digests.push_back(state_ns + digest_ns);
    }
    guest_watch(false);
    std::printf("-- %u of 512 blocks of main memory written in each tick\n", blocks);
    report("changed save", saves);
    report("changed load", loads);
    report("changed hash", hashes);
    report("the writes themselves, faults included", faults);
    report("8 ticks corrected, load and saves and faults", corrections);
    report("8 ticks corrected, digests too", with_digests);
}

/** Ends the program, which never returns by itself. */
struct Finished {};
} // namespace

int main(int argc, char **argv) {
    auto &diag = dfs::sys::fake_diagnostics();
    diag.native_promote = false;
    diag.realtime = false;
    diag.headless = true;
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 10;
    a_command_keeps_the_pad();
    const dfs::sys::WatchedMemory ram(PS2_RAM_SIZE);
    load_program(ram.data());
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
            open_port(1, 0, kPadBuffer + 0x100);
            uint64_t tick = 0;
            a_load_replays(tick);
            a_bad_state_changes_nothing();
            a_ring_corrects_a_guess(tick);
            changes_miss_nothing(tick);
            a_foreign_buffer_is_filled_whole(tick);
            a_disc_read_counts(tick);
            sixty_fields_replay(tick);
            time_the_state(tick, rounds);
            for (const unsigned blocks : {8u, 64u, 192u, 448u}) {
                time_the_changes(tick, std::max(rounds / 3, 2), blocks);
            }
            throw Finished{};
        });
        assert(false && "the program returned");
    } catch (const Finished &) {
        std::printf("guest state: every check passed\n");
    }
    k_shutdown();
    return 0;
}
