// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"

PlayerStats *Call::row(int32_t index) {
    return index < playerLimit()
               ? memory<PlayerStats>(globals.stats + (uint32_t)index * StatsStride)
               : nullptr;
}

float Call::matchTime() {
    return dfs_matchTime(word(globals.gameframe), *memory<float>(globals.frameSeconds));
}

void Call::StatsTick() {
    result(joy_buttons(controllerFor(0, false)));
}

void Call::StatsBodyPartHit() {
    auto from = arg(0) && arg(2) < 18 ? row(word(arg(0))) : nullptr;
    auto to = arg(2) == 11 ? row(word(arg(1))) : nullptr;
    dfs_bodyHit(from, to, arg(2));
}

void Call::StatsKillMade() {
    int32_t killer = arg(0) ? word(arg(0)) : 0;
    int32_t victim = word(arg(1));
    auto from = arg(0) ? row(killer) : nullptr;
    auto to = row(victim);
    // Signed slot checks also admit negative offsets in guest RAM.
    auto pairStat = [&](uint32_t player, uint32_t other, uint32_t stat) {
        return memory<float>(globals.stats + player * StatsStride +
                             offsetof(PlayerStats, characters) +
                             other * sizeof(PlayerStats::characters[0]) + stat * 4);
    };
    int32_t gun = from ? word(arg(0) + 260) : 33;
    auto gunStat = gun < 33 ? memory<float>(globals.stats + (uint32_t)killer * StatsStride +
                                            offsetof(PlayerStats, guns) +
                                            (uint32_t)gun * sizeof(PlayerStats::guns[0]) + 4)
                            : nullptr;
    dfs_kill(from, to, from && to ? pairStat(victim, killer, 1) : nullptr,
             from && to ? pairStat(killer, victim, 0) : nullptr, gunStat,
             from && word(arg(1) + 8) == 2, arg(0) == arg(1), matchTime());
}

void Call::StatsCalc() {
    int n = playerLimit();
    float seconds = matchTime();
    for (int i = 0; i < n; i++)
        dfs_calculateStats(row(i), seconds);
}

void Call::StatsLifeReset() {
    dfs_lifeReset(memory<LifeStats>(arg(0)));
}
void Call::StatsAddToLife() {
    auto stats = row(arg(1));
    static constexpr PlayerStats empty{};
    auto medals = param(18) - 6 >= 2 && !(param(20) & 32)
                      ? memory<int32_t>(globals.medals + arg(1) * 12, 3)
                      : nullptr;
    dfs_lifeAdd(memory<LifeStats>(arg(0)), stats ? stats : &empty, word(globals.gameframe), medals);
}
void Call::StatsGetOverallLifestats() {
    dfs_lifeCombine(memory<LifeStats>(arg(0)), memory<LifeStats>(arg(1)), memory<LifeStats>(arg(2)),
                    memory<LifeStats>(arg(3)));
}
void Call::StatsGetAward() {
    result((int32_t)arg(0) < 4 && (int32_t)arg(1) < 3
               ? word(globals.awards + arg(0) * 12 + arg(1) * 4)
               : 0);
}
void Call::StatsGetNumAwards() {
    result((int32_t)arg(0) < 4 ? dfs_awardCount(memory<int32_t>(globals.awards + arg(0) * 12, 3))
                               : 0);
}

void Call::StatsCalcMedals() {
    if (param(18) - 6 < 2 || (param(20) & 32))
        return;
    int n = playerLimit(), players = localPlayers();
    if (players < 0 || players > 4 || players > n ||
        word(globals.active_chars) > uint32_t(14 - players)) {
        runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    MedalMatch match{
        memory<PlayerStats>(globals.stats, n),
        players,
        n,
        int(param(18)),
        param(20),
        matchTime(),
        *memory<float>(globals.stat_limit),
        memory<int32_t[3]>(globals.medals, players),
        memory<uint32_t[3]>(globals.awards, players),
        seed(),
        count(),
        this,
        [](void *self, int g) -> int {
            return static_cast<Call *>(self)->comboField(g, 0);
        },
        [](void *self, int i) -> int {
            auto &c = *static_cast<Call *>(self);
            auto team = c.word(c.word(c.globals.chrinfo) + 4624 * i + 24);
            return c.guestCall(c.globals.gameGetRankTeam, team);
        },
        [](void *self, int medal) -> uint32_t {
            auto &c = *static_cast<Call *>(self);
            auto table = c.globals.medaltext;
            if (!c.globals.languages)
                return medal < 0 ? c.globals.stat_limit + 4 : c.word(table + 4 * medal);
            return c.languageText(medal < 0 ? 770 : *c.memory<int16_t>(table + 2 * medal));
        }};
    dfs_calcMedals(&match);
}
