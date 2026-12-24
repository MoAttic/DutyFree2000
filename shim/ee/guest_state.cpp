// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the guest state in their one order. The memory cards are files of the player and
// stay out, so a match that steps back must not write them.
#include "ee/guest_state.h"
#include "client/snd_public.h"
#include "ee/ee_state.h"
#include "ee/guest_parts.h"
#include "g_public.h"
#include "g_rng.h"
#include "shim.h"
#include <array>
#include <cstring>
#include <vector>

using dfs::guest::StateIo;
using dfs::guest::StatePart;
using dfs::guest::StateResult;

namespace {
/** Bytes for the registers and tables that a digest reads beside the memories. */
constexpr size_t kCoreBytes = size_t{1} << dfs::guest::kMebibyteShift;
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

/** Moves the view widening of each camera player, which reaches guest memory. */
void walk_view(StateIo &io) {
    for (GameViewSlot &slot : g_view_slots) {
        dfs::guest::fields(io, slot.player, slot.last);
    }
}

/** Every part, in the order of the layout version. */
constexpr std::array<StatePart, 11> kParts = {walk_kernel, walk_ee,    walk_vif,   walk_vu1,
                                              walk_gs,     walk_sound, walk_mixer, walk_iop_sound,
                                              walk_cd,     walk_pad,   walk_random};
/** The small parts a digest adds to the memories. */
constexpr std::array<StatePart, 6> kCoreParts = {walk_kernel, walk_vif, walk_vu1,
                                                 walk_cd,     walk_pad, walk_random};

/** Mixes one word into a lane. */
uint64_t mix(uint64_t lane, uint64_t word) {
    lane = (lane ^ word) * kMixFactor;
    return lane ^ (lane >> kMixShift);
}

/** Digests whole blocks of bytes, whose size is a multiple of all lanes. */
void digest(std::array<uint64_t, kLanes> &lanes, std::span<const uint8_t> bytes) {
    std::array<uint64_t, kLanes> words{};
    for (size_t at = 0; at + kLaneBytes <= bytes.size(); at += kLaneBytes) {
        std::memcpy(words.data(), bytes.data() + at, kLaneBytes);
        for (size_t i = 0; i < kLanes; ++i) {
            lanes[i] = mix(lanes[i], words[i]);
        }
    }
}

/** Walks the view after the other parts. */
constexpr std::array<StatePart, 12> kAllParts = [] {
    std::array<StatePart, 12> all{};
    for (size_t i = 0; i < kParts.size(); ++i) {
        all[i] = kParts[i];
    }
    all.back() = walk_view;
    return all;
}();
} // namespace

StateResult guest_save(std::span<uint8_t> bytes) {
    return k_flat() ? dfs::guest::save_parts(kAllParts, bytes) : StateResult::NotFlat;
}

StateResult guest_load(std::span<uint8_t> bytes) {
    return dfs::guest::load_parts(kAllParts, bytes);
}

uint64_t guest_hash() {
    static std::vector<uint8_t> core(kCoreBytes);
    std::array<uint64_t, kLanes> lanes{};
    for (size_t i = 0; i < kLanes; ++i) {
        lanes[i] = i + 1; // equal words in two lanes stay apart
    }
    digest(lanes, {g_ram, PS2_RAM_SIZE});
    digest(lanes, ee_state::g_spr);
    if (dfs::guest::save_parts(kCoreParts, core) != StateResult::Ok) {
        shim_missing("the kernel tables do not fit the digest");
    }
    digest(lanes, core);
    uint64_t result = 0;
    for (const uint64_t lane : lanes) {
        result = mix(result, lane);
    }
    return result;
}
