// SPDX-License-Identifier: GPL-3.0-or-later
// The host player on made up characters. Guest memory alone stands behind it, so this proves what
// it presses and not the offsets or the turn directions of the game.
#include "boot/game_botplayer.h"
#include "dfs_check.h"
#include "ee/guest.h"
#include <cstring>
#include <vector>

namespace {
using U = uint32_t;
namespace botplayer = dfs::botplayer;

constexpr U kSelf = 0x100000, kEnemy = 0x102000, kSelfProp = 0x110000, kEnemyProp = 0x111000;
constexpr U kPointer = 0x120000, kPlayer = 0x121000;
constexpr U kMemory = 0x200000;
constexpr uint16_t kFire = 1u << 11, kCross = 1u << 14;

U player_pointer() {
    return kPointer;
}

template <class T> void put(U at, T value) {
    std::memcpy(g_ram + at, &value, sizeof value);
}

/** Puts a character on a prop at a place of the level. */
void stand(U character, U prop, float x, float z) {
    put(prop + 48, x);
    put(prop + 52, 0.0f);
    put(prop + 56, z);
    put(prop + 80, 0.0f);
    put(prop + 352, character);
}

/** Hears both characters and gives the pad of one tick. */
PadInput tick(bool enemy_shown) {
    botplayer::heard(kSelfProp, true);
    botplayer::heard(kEnemyProp, enemy_shown);
    PadInput pad;
    botplayer::drive(pad);
    return pad;
}

/** It fires at a shown enemy straight ahead and walks to one that is far. */
void fires_ahead() {
    stand(kEnemy, kEnemyProp, 0, 10);
    botplayer::start(player_pointer);
    const PadInput pad = tick(true);
    CHECK((pad.buttons & kFire) != 0);
    CHECK(pad.axes[0] == kStickCenterByte);
    CHECK(pad.axes[3] < kStickCenterByte);
}

/** It turns to an enemy at the side and holds its fire. */
void turns_to_the_side() {
    stand(kEnemy, kEnemyProp, 10, 0);
    botplayer::start(player_pointer);
    const PadInput pad = tick(true);
    CHECK((pad.buttons & kFire) == 0);
    CHECK(pad.axes[0] < kStickCenterByte);
    CHECK(pad.axes[3] == kStickCenterByte);
}

/** An enemy that no viewport shows draws no fire, and a dead one draws nothing. */
void holds_without_sight() {
    stand(kEnemy, kEnemyProp, 0, 10);
    botplayer::start(player_pointer);
    CHECK((tick(false).buttons & kFire) == 0);
    put(kEnemy + 0xa9c, U{16});
    const PadInput pad = tick(true);
    CHECK(pad.buttons == 0 && pad.axes[3] == kStickCenterByte);
}

/** One that dies at the side holds the view without a shot or a step, and then the hold ends. */
void watches_a_fall() {
    put(kEnemy + 0xa9c, U{0});
    stand(kEnemy, kEnemyProp, 10, 0);
    botplayer::start(player_pointer);
    tick(false);
    put(kEnemy + 0xa9c, U{16});
    for (int i = 0; i < 90; ++i) {
        const PadInput pad = tick(false);
        CHECK(pad.axes[0] < kStickCenterByte && pad.axes[3] == kStickCenterByte);
        CHECK((pad.buttons & kFire) == 0);
    }
    CHECK(tick(false).axes[0] == kStickCenterByte);
    put(kEnemy + 0xa9c, U{0});
}

/** A player who stays frozen gets fire and cross pressed, and a moving one does not. */
void revives_the_frozen() {
    stand(kEnemy, kEnemyProp, 10, 0);
    botplayer::start(player_pointer);
    int presses = 0;
    for (int i = 0; i < 100; ++i) {
        presses += (tick(true).buttons & kCross) != 0;
    }
    CHECK(presses == 0);
    for (int i = 0; i < 200; ++i) {
        presses += (tick(true).buttons & kCross) != 0;
    }
    CHECK(presses > 0);
    put(kSelfProp + 48, 1.0f);
    CHECK((tick(true).buttons & kCross) == 0);
    put(kSelfProp + 48, 0.0f);
}

/** A menu, where one preview character or none is heard, keeps the pad it had. So does a stopped
 *  controller. */
void leaves_menus_alone() {
    botplayer::start(player_pointer);
    PadInput pad;
    pad.buttons = 7;
    botplayer::drive(pad);
    CHECK(pad.buttons == 7);
    botplayer::heard(kSelfProp, true);
    botplayer::drive(pad);
    CHECK(pad.buttons == 7);
    botplayer::stop();
    botplayer::heard(kSelfProp, true);
    botplayer::drive(pad);
    CHECK(pad.buttons == 7);
}
} // namespace

int main() {
    std::vector<uint8_t> memory(kMemory);
    g_ram = memory.data();
    put(kPointer, kPlayer);
    put(kPlayer + 384, kSelfProp);
    stand(kSelf, kSelfProp, 0, 0);
    fires_ahead();
    turns_to_the_side();
    holds_without_sight();
    watches_a_fall();
    revives_the_frozen();
    leaves_menus_alone();
    return test_finish();
}
