// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"

/** Named numbers of the stats routines: parameter slots, record offsets and table sizes. */
namespace {
constexpr int kActorGunOffset = 260;
constexpr int kAwardColumnCount = 3;
constexpr int kAwardRowBytes = 12;
constexpr int kAwardRowCount = 4;
constexpr int kParamFlagsIndex = 20;
constexpr int kParamModeIndex = 18;
} // namespace

/** Returns the stats row of a player, or null when the index is beyond the player limit. */
PlayerStats *Call::row(int32_t index) {
    return index < playerLimit()
               ? memory<PlayerStats>(globals.stats + (uint32_t)index * StatsStride)
               : nullptr;
}

/** Returns the elapsed match time in seconds. */
float Call::matchTime() {
    return dfs_matchTime(sword(globals.gameframe), *memory<float>(globals.frameSeconds));
}

/** Runs the guest statsBodyPartHit, then tells the body listener about the hit. */
void Call::StatsBodyPartHit() {
    const uint32_t shooter = arg(0), target = arg(1), part = arg(2);
    runBody();
    if (const auto hit = game_body_hooks().hit) {
        hit(shooter, target, part);
    }
}

/** Runs the guest statsKillMade, then tells the body listener about the kill. */
void Call::StatsKillMade() {
    const uint32_t killer = arg(0), victim = arg(1);
    runBody();
    if (const auto killed = game_body_hooks().killed) {
        killed(killer, victim, game_pose(ram, ctx, runtime));
    }
}

/** Returns the buttons of the first controller for the stats tick. */
void Call::StatsTick() {
    result(joy_buttons(controllerFor(0, false)));
}

/** Resets the life stats record. */
void Call::StatsLifeReset() {
    dfs_lifeReset(memory<LifeStats>(arg(0)));
}
/** Returns one award of a player, or zero when the index is out of range. */
void Call::StatsGetAward() {
    result((int32_t)arg(0) < kAwardRowCount && (int32_t)arg(1) < kAwardColumnCount
               ? word(globals.awards + arg(0) * kAwardRowBytes + arg(1) * kWordBytes)
               : 0);
}
/** Counts the awards of a player. */
void Call::StatsGetNumAwards() {
    result((int32_t)arg(0) < kAwardRowCount
               ? dfs_awardCount(
                     memory<int32_t>(globals.awards + arg(0) * kAwardRowBytes, kAwardColumnCount))
               : 0);
}
