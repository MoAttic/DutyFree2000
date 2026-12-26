// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"

/** Named numbers of the stats routines: parameter slots, record offsets and table sizes. */
namespace {
constexpr int kActorBytes = 4624;
constexpr int kActorGunOffset = 260;
constexpr int kActorModeOffset = 8;
constexpr int kActorTeamOffset = 24;
constexpr int kAwardColumnCount = 3;
constexpr int kAwardRowBytes = 12;
constexpr int kAwardRowCount = 4;
constexpr int kBodyPartHead = 11;
constexpr int kBodyPartLimit = 18;
constexpr int kMaxLocalPlayers = 4;
constexpr int kMedalActorLimit = 14;
constexpr int kMedalColumnCount = 3;
constexpr int kMedalMissingTextKey = 770;
constexpr int kMedalModeBase = 6;
constexpr int kMedalRowBytes = 12;
constexpr int kNoMedalsFlag = 32;
constexpr int kParamFlagsIndex = 20;
constexpr int kParamModeIndex = 18;
constexpr uint32_t kCharacterStatBytes = sizeof(PlayerStats::characters[0]);
constexpr uint32_t kCharactersOffset = offsetof(PlayerStats, characters);
constexpr uint32_t kGunStatBytes = sizeof(PlayerStats::guns[0]);
constexpr uint32_t kGunsOffset = offsetof(PlayerStats, guns);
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

/** Returns the buttons of the first controller for the stats tick. */
void Call::StatsTick() {
    result(joy_buttons(controllerFor(0, false)));
}

/** Records a hit on a body part for the shooter and the target. */
void Call::StatsBodyPartHit() {
    auto from = arg(0) && arg(2) < kBodyPartLimit ? row(sword(arg(0))) : nullptr;
    auto to = arg(2) == kBodyPartHead ? row(sword(arg(1))) : nullptr;
    dfs_bodyHit(from, to, arg(2));
    if (const auto hit = game_body_hooks().hit) {
        hit(arg(0), arg(1), arg(2));
    }
}

/** Records a kill for the killer, the victim and the gun used. */
void Call::StatsKillMade() {
    int32_t killer = arg(0) ? sword(arg(0)) : 0;
    int32_t victim = sword(arg(1));
    auto from = arg(0) ? row(killer) : nullptr;
    auto to = row(victim);
    // Signed slot checks also admit negative offsets in guest RAM.
    auto pairStat = [&](uint32_t player, uint32_t other, uint32_t stat) {
        return memory<float>(globals.stats + player * StatsStride + kCharactersOffset +
                             other * kCharacterStatBytes + stat * kWordBytes);
    };
    int32_t gun = from ? sword(arg(0) + kActorGunOffset) : kGunCount;
    auto gunStat =
        gun < kGunCount
            ? memory<float>(globals.stats + static_cast<uint32_t>(killer) * StatsStride +
                            kGunsOffset + static_cast<uint32_t>(gun) * kGunStatBytes + kWordBytes)
            : nullptr;
    const auto victimIndex = static_cast<uint32_t>(victim);
    const auto killerIndex = static_cast<uint32_t>(killer);
    const auto victim_pair = from && to ? pairStat(victimIndex, killerIndex, 1) : nullptr;
    const auto killer_pair = from && to ? pairStat(killerIndex, victimIndex, 0) : nullptr;
    const KillEvent kill = {from,
                            to,
                            victim_pair,
                            killer_pair,
                            gunStat,
                            from && word(arg(1) + kActorModeOffset) == 2,
                            arg(0) == arg(1),
                            matchTime()};
    dfs_kill(&kill);
    if (const auto killed = game_body_hooks().killed) {
        killed(arg(0), arg(1), game_pose(ram, ctx, runtime));
    }
}

/** Recalculates the derived stats of every player. */
void Call::StatsCalc() {
    int n = playerLimit();
    float seconds = matchTime();
    for (int i = 0; i < n; i++) {
        dfs_calculateStats(row(i), seconds);
    }
}

/** Resets the life stats record. */
void Call::StatsLifeReset() {
    dfs_lifeReset(memory<LifeStats>(arg(0)));
}
/** Adds the stats of a player to a life stats record. */
void Call::StatsAddToLife() {
    auto stats = row(sarg(1));
    static constexpr PlayerStats empty{};
    auto medals =
        param(kParamModeIndex) - kMedalModeBase >= 2 && !(param(kParamFlagsIndex) & kNoMedalsFlag)
            ? memory<int32_t>(globals.medals + arg(1) * kMedalRowBytes, kMedalColumnCount)
            : nullptr;
    dfs_lifeAdd(memory<LifeStats>(arg(0)), stats ? stats : &empty, sword(globals.gameframe),
                medals);
}
/** Combines four life stats records into the overall stats. */
void Call::StatsGetOverallLifestats() {
    dfs_lifeCombine(memory<LifeStats>(arg(0)), memory<LifeStats>(arg(1)), memory<LifeStats>(arg(2)),
                    memory<LifeStats>(arg(kArg3)));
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

/** Calculates the medals and awards of every player at the end of a match. */
void Call::StatsCalcMedals() {
    if (param(kParamModeIndex) - kMedalModeBase < 2 || (param(kParamFlagsIndex) & kNoMedalsFlag)) {
        return;
    }
    int n = playerLimit(), players = localPlayers();
    const bool miscounted = players < 0 || players > kMaxLocalPlayers || players > n;
    if (miscounted || word(globals.active_chars) > uint32_t(kMedalActorLimit - players)) {
        runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    const auto rows = static_cast<uint32_t>(n), localCount = static_cast<uint32_t>(players);
    MedalMatch match{
        memory<PlayerStats>(globals.stats, rows),
        players,
        n,
        int(param(kParamModeIndex)),
        param(kParamFlagsIndex),
        matchTime(),
        *memory<float>(globals.stat_limit),
        memory<int32_t[kMedalColumnCount]>(globals.medals, localCount),
        memory<uint32_t[kAwardColumnCount]>(globals.awards, localCount),
        seed(),
        count(),
        this,
        [](void *self, int g) -> int {
            return static_cast<Call *>(self)->comboField(static_cast<uint32_t>(g), 0);
        },
        [](void *self, int i) -> int {
            auto &c = *static_cast<Call *>(self);
            auto team = c.word(c.word(c.globals.chrinfo) + kActorBytes * static_cast<uint32_t>(i) +
                               kActorTeamOffset);
            return c.guestCall(c.globals.gameGetRankTeam, team);
        },
        [](void *self, int medal) -> uint32_t {
            auto &c = *static_cast<Call *>(self);
            auto table = c.globals.medaltext;
            if (!c.globals.languages) {
                return medal < 0 ? c.globals.stat_limit + kWordBytes
                                 : c.word(table + kWordBytes * static_cast<uint32_t>(medal));
            }
            return c.languageText(static_cast<uint32_t>(
                medal < 0 ? kMedalMissingTextKey
                          : *c.memory<int16_t>(table + 2 * static_cast<uint32_t>(medal))));
        }};
    dfs_calcMedals(&match);
}
