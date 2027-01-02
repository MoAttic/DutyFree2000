// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the guest state in their one order, and the memories with the blocks that changed.
// The memory cards are files of the player and stay out, so a match that steps back must not write
// them.
#include "ee/guest_state.h"
#include "client/snd_public.h"
#include "ee/ee_state.h"
#include "ee/guest_parts.h"
#include "g_joy_input.h"
#include "g_public.h"
extern "C" {
#include "g_rng.h"
}
#include "gs/gs_state.h"
#include "shim.h"
#include "sys/sys_watch.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

using dfs::guest::StateIo;
using dfs::guest::StatePart;
using dfs::guest::StateResult;
using dfs::sys::kWatchBlockBytes;
using dfs::sys::WatchedMemory;

namespace {
/** Bytes for the registers and tables that a digest reads beside the memories. */
constexpr size_t kCoreMebibytes = 6;
constexpr size_t kCoreBytes = kCoreMebibytes << dfs::guest::kMebibyteShift;
/** The lanes a digest runs side by side, and the bytes one step of all lanes takes. */
constexpr size_t kLanes = 4;
constexpr size_t kLaneBytes = kLanes * sizeof(uint64_t);
/** The multiplier and the shift that mix one word into a lane. */
constexpr uint64_t kMixFactor = 0x9E3779B97F4A7C15ull;
constexpr unsigned kMixShift = 32;

/** Moves the Shared random record and the seed of the guest generator. */
void walk_random(StateIo &io) {
    GameRngState state{};
    if (!io.loading() && !game_rng_save(&state)) {
        io.fail();
        return;
    }
    io.block(state.shared);
    dfs::guest::fields(io, state.guest_seed, state.pinned, state.draws);
    if (io.loading() && io.ok() && !game_rng_load(&state)) {
        io.fail();
    }
}

/** Moves the pads of the last step and the turns that wait for a player tick. */
void walk_pad(StateIo &io) {
    for (GamePadSeat &seat : g_pad_seats) {
        dfs::guest::fields(io, seat.pad.connected, seat.pad.buttons, seat.pad.axes,
                           seat.pad.look.yaw, seat.pad.look.pitch, seat.waiting.yaw,
                           seat.waiting.pitch, seat.fields);
    }
}

/** Moves the view widening of each camera player, which reaches guest memory. */
void walk_view(StateIo &io) {
    for (GameViewSlot &slot : g_view_slots) {
        dfs::guest::fields(io, slot.player, slot.last);
    }
}

/** Every table, in the order of the layout version. */
constexpr std::array<StatePart, 12> kTables = {walk_kernel, walk_ee,     walk_vif,   walk_vu1,
                                               walk_gs,     walk_sound,  walk_mixer, walk_cd,
                                               walk_pad,    walk_random, walk_view,  walk_bodies};
/** The tables a digest adds to the memories. */
constexpr std::array<StatePart, 7> kCoreParts = {walk_kernel, walk_vif,    walk_vu1,   walk_cd,
                                                 walk_pad,    walk_random, walk_bodies};

/** Mixes one word into a lane. */
uint64_t mix(uint64_t lane, uint64_t word) {
    lane = (lane ^ word) * kMixFactor;
    return lane ^ (lane >> kMixShift);
}

/** Digests whole blocks of bytes, whose size is a multiple of all lanes. */
uint64_t digest(std::span<const uint8_t> bytes) {
    std::array<uint64_t, kLanes> lanes{}, words{};
    for (size_t i = 0; i < kLanes; ++i) {
        lanes[i] = i + 1; // equal words in two lanes stay apart
    }
    for (size_t at = 0; at + kLaneBytes <= bytes.size(); at += kLaneBytes) {
        std::memcpy(words.data(), bytes.data() + at, kLaneBytes);
        for (size_t i = 0; i < kLanes; ++i) {
            lanes[i] = mix(lanes[i], words[i]);
        }
    }
    uint64_t result = 0;
    for (const uint64_t lane : lanes) {
        result = mix(result, lane);
    }
    return result;
}

/** One memory of the guest with its place in the state. */
struct Bank {
    std::span<uint8_t> live;
    size_t offset;
};

/** How many memories the state holds. */
constexpr size_t kBanks = 3;

/** The memories in the order of the layout version. */
std::array<Bank, kBanks> banks() {
    const std::span<uint8_t> main{g_ram, PS2_RAM_SIZE};
    const std::span<uint8_t> gs{reinterpret_cast<uint8_t *>(gs_vram),
                                kGsVramWords * sizeof(uint32_t)};
    const std::span<uint8_t> sound = sound_spu_memory();
    const size_t behind_main = kGuestTableBytes + main.size();
    static_assert(kGuestMemoryBytes % kWatchBlockBytes == 0);
    return {{{main, kGuestTableBytes}, {gs, behind_main}, {sound, behind_main + gs.size()}}};
}

/** When each block of one memory last changed, and the digest of each block of main memory. */
struct Trace {
    WatchedMemory *memory = nullptr;
    std::vector<uint64_t> changed;           // the epoch of the last change of a block
    std::vector<uint64_t> digests, digested; // the digest of a block and the epoch it was made in
};

/** What a buffer held when its last save or load ended. */
struct Slot {
    const uint8_t *buffer;
    uint64_t epoch;  // the guest had the memory of the buffer at the end of this epoch
    size_t used;     // the bytes of the tables
    uint64_t tables; // their digest, which tells whether the buffer still is what was written
};

/** The watch over the memories. An epoch ends at every collect, so a block that changed later has a
 *  higher epoch than every slot from before. */
struct Watch {
    bool wanted = false;
    uint64_t epoch = 0;
    std::array<Trace, kBanks> traces;
    std::vector<Slot> slots;
    std::vector<uint32_t> written;
};
Watch g_watch;

/** Tells whether the watch runs over the memories the guest has now. */
bool bound() {
    const auto now = banks();
    return std::equal(now.begin(), now.end(), g_watch.traces.begin(),
                      [](const Bank &bank, const Trace &trace) {
                          return trace.memory && trace.memory->data() == bank.live.data();
                      });
}

/** Ends the watch over every memory. */
void unbind() {
    for (Trace &trace : g_watch.traces) {
        if (trace.memory) {
            trace.memory->watch(false);
        }
        trace = {};
    }
    g_watch.slots.clear();
}

/** Starts the watch over the memories of the guest. Every block counts as changed. */
void bind() {
    unbind();
    const auto now = banks();
    ++g_watch.epoch;
    for (size_t i = 0; i < now.size(); ++i) {
        WatchedMemory *memory = WatchedMemory::find(now[i].live.data());
        if (!memory || memory->bytes().size() != now[i].live.size()) {
            shim_missing("a guest memory that cannot be watched");
        }
        Trace &trace = g_watch.traces[i];
        trace.memory = memory;
        trace.changed.assign(memory->blocks(), g_watch.epoch);
        trace.digests.assign(memory->blocks(), 0);
        trace.digested.assign(memory->blocks(), 0);
        memory->watch(true);
    }
}

/** Notes which blocks of a memory changed since the last look, in the running epoch. */
void note_changes(Trace &trace) {
    trace.memory->collect(g_watch.written);
    for (const uint32_t block : g_watch.written) {
        trace.changed[block] = g_watch.epoch;
    }
}

/** Ends an epoch over every memory. The raster thread has to be idle. */
void end_epoch() {
    ++g_watch.epoch;
    for (Trace &trace : g_watch.traces) {
        note_changes(trace);
    }
}

/** Calls an action with the first block and the length of every run of blocks that changed after an
 *  epoch. */
template <class Action> void changed_runs(const Trace &trace, uint64_t since, Action action) {
    const auto &changed = trace.changed;
    for (size_t from = 0; from < changed.size(); ++from) {
        if (changed[from] <= since) {
            continue;
        }
        size_t to = from + 1;
        while (to < changed.size() && changed[to] > since) {
            ++to;
        }
        action(from, to - from);
        from = to;
    }
}

/** Finds what the watch knows of a buffer. Null for one it did not fill or that was written since.
 */
Slot *known(std::span<const uint8_t> bytes) {
    const auto slot = std::find_if(g_watch.slots.begin(), g_watch.slots.end(),
                                   [&](const Slot &s) { return s.buffer == bytes.data(); });
    if (slot == g_watch.slots.end() || digest(bytes.first(slot->used)) != slot->tables) {
        return nullptr;
    }
    return &*slot;
}

/** Remembers that a buffer and the guest hold the same memory now. */
void remember(std::span<const uint8_t> bytes, size_t used) {
    const Slot now{bytes.data(), g_watch.epoch, used, digest(bytes.first(used))};
    for (Slot &slot : g_watch.slots) {
        if (slot.buffer == now.buffer) {
            slot = now;
            return;
        }
    }
    g_watch.slots.push_back(now);
}

/** Copies a range of a saved memory into the guest. */
void restore(const Bank &bank, std::span<const uint8_t> bytes, size_t from, size_t count) {
    const auto live = bank.live.subspan(from, count);
    dfs::sys::watch_touch(live);
    dfs::guest::copy_used(live, bytes.subspan(bank.offset + from, count));
    if (reinterpret_cast<uint8_t *>(gs_vram) == bank.live.data()) {
        gs_vram_replaced(from, count);
    }
}
} // namespace

StateResult guest_save(std::span<uint8_t> bytes) {
    if (!k_flat()) {
        return StateResult::NotFlat;
    }
    if (bytes.size() < kGuestStateBytes) {
        return StateResult::TooSmall;
    }
    size_t used = 0;
    const auto result = dfs::guest::save_parts(kTables, bytes.first(kGuestTableBytes), &used);
    if (result != StateResult::Ok) {
        return result;
    }
    for (const Bank &bank : banks()) {
        dfs::guest::copy_used(bytes.subspan(bank.offset, bank.live.size()), bank.live);
    }
    return StateResult::Ok;
}

StateResult guest_load(std::span<uint8_t> bytes) {
    if (bytes.size() < kGuestStateBytes) {
        return StateResult::WrongSize;
    }
    const auto result = dfs::guest::load_parts(kTables, bytes.first(kGuestTableBytes));
    if (result == StateResult::Ok) {
        for (const Bank &bank : banks()) {
            restore(bank, bytes, 0, bank.live.size());
        }
    }
    return result;
}

void guest_watch(bool on) {
    g_watch.wanted = on;
    if (!on) {
        unbind();
    }
}

bool guest_watching() {
    return g_watch.wanted;
}

StateResult guest_save_changed(std::span<uint8_t> bytes) {
    if (!g_watch.wanted) {
        shim_missing("a save of changes without the watch");
    }
    if (!k_flat()) {
        return StateResult::NotFlat;
    }
    if (bytes.size() < kGuestStateBytes) {
        return StateResult::TooSmall;
    }
    if (!bound()) {
        bind();
    }
    const Slot *slot = known(bytes);
    const uint64_t since = slot ? slot->epoch : 0;
    // Behind the tables of the older save the buffer is zero already.
    size_t used = slot ? slot->used : 0;
    const auto result = dfs::guest::save_parts(kTables, bytes.first(kGuestTableBytes), &used);
    if (result != StateResult::Ok) {
        return result;
    }
    end_epoch(); // the walk over the GS has waited for the raster thread
    const auto now = banks();
    for (size_t i = 0; i < now.size(); ++i) {
        changed_runs(g_watch.traces[i], since, [&](size_t first, size_t count) {
            const size_t from = first * kWatchBlockBytes;
            const size_t size = count * kWatchBlockBytes;
            dfs::guest::copy_used(bytes.subspan(now[i].offset + from, size),
                                  now[i].live.subspan(from, size));
        });
    }
    remember(bytes, used);
    return StateResult::Ok;
}

StateResult guest_load_changed(std::span<uint8_t> bytes) {
    if (!g_watch.wanted || !bound()) {
        shim_missing("a load of changes without the watch");
    }
    if (bytes.size() < kGuestStateBytes) {
        return StateResult::WrongSize;
    }
    const Slot *slot = known(bytes);
    if (!slot) {
        return StateResult::WrongSize; // no save of this watch, so nothing says what differs
    }
    const Slot held = *slot;
    const auto result = dfs::guest::load_parts(kTables, bytes.first(kGuestTableBytes));
    if (result != StateResult::Ok) {
        return result;
    }
    end_epoch();
    const auto now = banks();
    for (size_t i = 0; i < now.size(); ++i) {
        changed_runs(g_watch.traces[i], held.epoch, [&](size_t first, size_t count) {
            restore(now[i], bytes, first * kWatchBlockBytes, count * kWatchBlockBytes);
        });
    }
    end_epoch(); // what the load wrote is a change for every other buffer
    remember(bytes, held.used);
    return StateResult::Ok;
}

uint64_t guest_hash() {
    static std::vector<uint8_t> core(kCoreBytes);
    static size_t used = 0;
    if (dfs::guest::save_parts(kCoreParts, core, &used) != StateResult::Ok) {
        shim_missing("the kernel tables do not fit the digest");
    }
    uint64_t result = mix(digest(std::span(core).first(used)), digest(ee_state::g_spr));
    const std::span<const uint8_t> main{g_ram, PS2_RAM_SIZE};
    const bool watched = g_watch.wanted;
    if (watched && !bound()) {
        bind();
    }
    Trace &trace = g_watch.traces.front();
    if (watched) {
        ++g_watch.epoch;
        note_changes(trace);
    }
    for (size_t block = 0; block < main.size() / kWatchBlockBytes; ++block) {
        const auto bytes = main.subspan(block * kWatchBlockBytes, kWatchBlockBytes);
        if (!watched) {
            result = mix(result, digest(bytes));
            continue;
        }
        if (trace.changed[block] > trace.digested[block]) {
            trace.digests[block] = digest(bytes);
            trace.digested[block] = g_watch.epoch;
        }
        result = mix(result, trace.digests[block]);
    }
    return result;
}
