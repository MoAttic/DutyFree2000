// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_stats_native.h"
extern "C" {
#include "g_joy.h"
#include "g_state.h"
#include "g_stats.h"
}
#include "g_joy_native.h"
#include "g_public.h"
#include <cstddef>

namespace {
/** Record offsets, sizes and limits of game/stats.c. */
constexpr int kGunCount = 33;
constexpr int kPlayerStatsRowCount = 14;
constexpr int kAwardColumnCount = 3;
constexpr int kAwardRowBytes = 12;
constexpr int kAwardRowCount = 4;
} // namespace

/** The players that have a row of statistics. */
int32_t StatsUnit::playerLimit() const {
    return dfs_playerLimit(*memory<int32_t>(globals.game_params + kGameParamsModeOffset),
                           *memory<uint32_t>(globals.game_params + kGameParamsFlagsOffset),
                           *memory<int32_t>(globals.local_count),
                           *memory<int32_t>(globals.active_chars));
}

/** One value of a player, or null for a player without a row. */
float *StatsUnit::stat(uint32_t offset) const {
    if (static_cast<int32_t>(arg(1)) >= playerLimit()) {
        return nullptr;
    }
    return memory<float>(globals.stats + arg(1) * StatsStride + offset + arg(0) * kWordBytes);
}

/** One value of a gun of a player, or null. */
float *StatsUnit::gunStat() const {
    return static_cast<int32_t>(arg(2)) < kGunCount
               ? stat(static_cast<uint32_t>(offsetof(PlayerStats, guns) +
                                            arg(2) * sizeof(PlayerStats::guns[0])))
               : nullptr;
}

/** One value of a character of a player, or null. */
float *StatsUnit::charStat() const {
    return static_cast<int32_t>(arg(2)) < playerLimit()
               ? stat(static_cast<uint32_t>(offsetof(PlayerStats, characters) +
                                            arg(2) * sizeof(PlayerStats::characters[0])))
               : nullptr;
}

/** Returns a value of a gun. */
void StatsUnit::StatsGetGun() {
    auto p = gunStat();
    ctx->f[0] = p ? *p : 0;
}

/** Returns a value of a character. */
void StatsUnit::StatsGetChar() {
    auto p = charStat();
    ctx->f[0] = p ? *p : 0;
}

/** Sets a value of a gun. */
void StatsUnit::StatsSetGun() {
    if (auto p = gunStat()) {
        *p = ctx->f[kFpArg0];
    }
}

/** Sets a value of a character. */
void StatsUnit::StatsSetChar() {
    if (auto p = charStat()) {
        *p = ctx->f[kFpArg0];
    }
}

/** Clears one row of statistics. */
void StatsUnit::StatsResetStruct() {
    dfs_resetStatsRow(memory<PlayerStats>(arg(0)), *memory<float>(globals.stat_limit - kWordBytes));
}

/** Clears the statistics of every player. */
void StatsUnit::StatsReset() {
    dfs_resetStats(memory<PlayerStats>(globals.stats, kPlayerStatsRowCount),
                   *memory<float>(globals.stat_limit - kWordBytes));
}

/** Clears the statistics for a new match. */
void StatsUnit::StatsRestart() {
    StatsReset();
}

/** Sets a value of a player. */
void StatsUnit::StatsSet() {
    if (auto value = stat()) {
        *value = ctx->f[kFpArg0];
    }
}

/** Adds to a value of a player. */
void StatsUnit::StatsAdd() {
    if (auto value = stat()) {
        *value += ctx->f[kFpArg0];
    }
}

/** Returns a value of a player. */
void StatsUnit::StatsGet() {
    auto value = stat();
    ctx->f[0] = value ? *value : 0.0f;
}

/** Runs the guest statsBodyPartHit, then tells the body listener about the hit. */
void StatsUnit::StatsBodyPartHit() {
    const uint32_t shooter = arg(0), target = arg(1), part = arg(2);
    runBody();
    if (const auto hit = game_body_hooks().hit; hit && !game_demo_replaying(ram)) {
        hit(shooter, target, part);
    }
}

/** Runs the guest statsKillMade, then tells the body listener about the kill. */
void StatsUnit::StatsKillMade() {
    const uint32_t killer = arg(0), victim = arg(1);
    runBody();
    if (const auto killed = game_body_hooks().killed; killed && !game_demo_replaying(ram)) {
        killed(killer, victim, game_pose(ram, ctx, runtime));
    }
}

/** Returns the buttons of the first controller for the stats tick. */
void StatsUnit::StatsTick() {
    result(joy_buttons(player_controller(*this, 0, false)));
}

/** Resets the life stats record. */
void StatsUnit::StatsLifeReset() {
    dfs_lifeReset(memory<LifeStats>(arg(0)));
}

/** Returns one award of a player, or zero when the index is out of range. */
void StatsUnit::StatsGetAward() {
    result((int32_t)arg(0) < kAwardRowCount && (int32_t)arg(1) < kAwardColumnCount
               ? word(globals.awards + arg(0) * kAwardRowBytes + arg(1) * kWordBytes)
               : 0);
}

/** Counts the awards of a player. */
void StatsUnit::StatsGetNumAwards() {
    result((int32_t)arg(0) < kAwardRowCount
               ? dfs_awardCount(
                     memory<int32_t>(globals.awards + arg(0) * kAwardRowBytes, kAwardColumnCount))
               : 0);
}
