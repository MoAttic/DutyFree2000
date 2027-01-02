// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_enemy_native.h"
extern "C" {
#include "g_actors.h"
#include "g_environment.h"
}

namespace {
/** Record offsets, sizes and limits of enemy/enemy.c. */
constexpr int kBagSpawnLimit = 6;
constexpr int kBaseEntryBytes = 8;
constexpr int kDropSpawnLimit = 20;
constexpr int kEscortLimit = 5;
constexpr int kHealthSpawnLimit = 25;
constexpr uint32_t kSpawnEntryBytes = 8u;
constexpr int kWeaponSpawnLimit = 35;
constexpr int kActorBodyOffset = 352;
constexpr int kActorMovingOffset = 484;
constexpr int kActorPadOffset = 684;
constexpr int kActorTargetOffset = 2788;
constexpr int kBodyFallbackPadOffset = 100;
constexpr int kBodyGoalPadOffset = 680;
constexpr int kBodyHomePadOffset = 36;
constexpr int kModeWithBases = 6;
constexpr int kTargetKind256 = 256;
constexpr int kTargetKind64 = 64;
constexpr int kTargetKind8 = 8;
constexpr int kTargetKindOffset = 8;
constexpr uint32_t kActorScoreBytes = sizeof(ActorScore);

/** Appends a spawn point to a pickup table up to its limit. */
void spawn(GuestCall &c, uint32_t table, uint32_t size, int limit) {
    auto count = c.memory<int32_t>(size);
    dfs_addSpawn(c.memory<uint32_t>(table + kSpawnEntryBytes * static_cast<uint32_t>(*count), 2),
                 count, limit, c.arg(0), c.arg(1));
}
} // namespace

/** Adds a spawn point to the weapon pickup list. */
void EnemyUnit::enemyAddToWeaponList() {
    spawn(*this, globals.weaponspawn, globals.numPickupWeapons, kWeaponSpawnLimit);
}

/** Adds a spawn point to the bag pickup list. */
void EnemyUnit::enemyAddToBagList() {
    spawn(*this, globals.bagspawn, globals.numPickupBags, kBagSpawnLimit);
}

/** Adds a spawn point to the health pickup list. */
void EnemyUnit::enemyAddToHealthList() {
    spawn(*this, globals.healthspawn, globals.numPickupHealth, kHealthSpawnLimit);
}

/** Adds a spawn point to the drop pickup list. */
void EnemyUnit::enemyAddToDropList() {
    spawn(*this, globals.dropspawn, globals.numPickupDrops, kDropSpawnLimit);
}

/** Returns the number of enemy bases. */
void EnemyUnit::enemyGetNumBases() {
    result(word(globals.numBases));
}

/** Returns the entry of one enemy base. */
void EnemyUnit::enemyGetBase() {
    result(word(globals.bases + arg(0) * kBaseEntryBytes + kWordBytes));
}

/** Appends an escort to the escort list up to its limit. */
void EnemyUnit::enemyAddToEscortList() {
    auto &count = slot(globals.numEscorts);
    slot(globals.escort + kWordBytes * count) = arg(0);
    if (static_cast<int32_t>(count) < kEscortLimit) {
        ++count;
    }
}

/** Returns the index of another enemy standing on a pad. */
void EnemyUnit::enemyOnPad() {
    const uint32_t n = word(globals.active_chars);
    auto self = word(word(arg(0) + kActorBodyOffset));
    for (uint32_t i = 0; i < n; ++i) {
        if (i != self &&
            word(word(globals.chrinfo) + i * kActorScoreBytes + kActorPadOffset) == arg(1)) {
            return result(i);
        }
    }
    result(0);
}

/** Returns the pad an enemy is heading for from its target. */
void EnemyUnit::enemyGetTargetPad() {
    auto actor = word(arg(0) + kActorBodyOffset);
    bool moving = word(actor + kActorMovingOffset);
    if (param(kParamModeIndex) == 1 && moving) {
        return result(word(actor + kActorPadOffset));
    }
    auto target = word(actor + kActorTargetOffset);
    switch (word(target + kTargetKindOffset)) {
    case kTargetKind64:
        return result(moving ? word(actor + kActorPadOffset)
                             : word(word(target + kActorBodyOffset) + kBodyHomePadOffset));
    case 1:
        if (param(kParamModeIndex) == kModeWithBases) {
            return result(word(globals.bases + kBaseEntryBytes * word(globals.currentbase)));
        }
        break;
    case kTargetKind8:
        return result(word(word(target + kActorBodyOffset) + kBodyGoalPadOffset));
    case kTargetKind256:
        return result(word(word(target + kActorBodyOffset) + kBodyFallbackPadOffset));
    default:
        break;
    }
    result(-1);
}
