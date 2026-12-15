// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"

uint32_t Call::word(uint32_t address) const {
    return *memory<uint32_t>(address);
}
uint32_t Call::cheats() const {
    return word(globals.allowedcheats) & word(globals.selectedcheats) &
           word(globals.unlockedcheats);
}
uint32_t Call::param(unsigned i) const {
    return word(globals.game_params + i * 4);
}
uint32_t Call::challenge() const {
    return globals.challengedefs + param(17) * 64;
}

void Call::gameModeDisplayRank() {
    int rank = dfs_rank(param(18), param(17), param(20) & 32);
    result(rank < 0 ? (int32_t)word(word(challenge() + 48) + 16) >= 0 : rank);
}

void Call::lvGetTuneNum() {
    if (guestCall(globals.bossCheckParm, globals.soundOption))
        return result(0);
    if (word(globals.level) != 100)
        return levelField(LevelTune);
    uint32_t info = guestCall(globals.mmfileGetInfo, word(globals.mmtempbuffer));
    auto tune = memory<uint16_t>(info + 8, 2);
    result(dfs_mapTune(tune[0], tune[1]));
}

uint32_t Call::combos() {
    uint32_t mode = param(18), level = word(globals.level);
    auto preset = [&](uint32_t index) { return globals.gunpresets + index * 20; };
    if (mode == 7) {
        if (cheats() & 64) {
            auto slots = memory<int32_t>(globals.temporary, 5);
            for (int i = 4; i >= 0; i--)
                slots[i] = 11;
            return globals.temporary;
        }
        if (cheats() & 128)
            return preset(17);
        if (auto setup = dfs_levelSetup(&globals.setups, level, mode))
            return preset(word(setup + 4));
    } else if (mode == 6)
        return preset(dfs_storyPreset(level));
    else if (param(20) & 32) {
        int32_t id = word(challenge() + 24);
        return id >= 0 ? preset(id) : challenge() + 28;
    }
    auto slots = memory<int32_t>(globals.temporary, 5);
    for (int i = 0; i < 5; i++)
        slots[i] = guestCall(globals.frontmpgGetGunComboNum, i);
    return globals.temporary;
}

void Call::lvGetGunComboNums() {
    result(combos());
}
void Call::lvIsValidGunCombo() {
    result(dfs_hasCombo(memory<int32_t>(combos(), 5), arg(0)));
}

void Call::wind(float *out) {
    bool positional = globals.g_SinTable != 0;
    dfs_wind(out, positional ? memory<float>(arg(0), 3) : nullptr,
             memory<float>(globals.weather, positional ? 16 : 13),
             positional ? memory<float>(globals.g_SinTable, 2048) : nullptr);
}
void Call::weatherGetWindAtPosition() {
    wind(memory<float>(arg(2), 3));
}
void Call::weatherCalcWindStrengthInDir() {
    float vector[3];
    wind(vector);
    ctx->f[0] = dfs_strength(vector, globals.g_SinTable ? memory<float>(arg(2), 3) : nullptr);
}
void Call::decalGetRoomFromProp() {
    result(word(arg(0) + 8) == 256 ? word(globals.s_MovingPropRoom) : word(arg(0) + 12));
}
void Call::decalGetBulletTexScaleCol() {
    dfs_decalStyle(arg(0), memory<uint32_t>(arg(1)), memory<float>(arg(2)),
                   memory<uint32_t>(arg(3)), cheats() & 16, seed(), count());
}

void Call::disconnect() {
    uint32_t base = word(globals.bullets), address = base + arg(0) * BulletStride;
    auto node = memory<BulletLinks>(address + 4);
    int32_t owner = word(address + 108);
    if (owner >= 0) {
        auto attached = memory<uint32_t>(word(globals.chrinfo) + owner * 0x1210u + 0x11c0, 20);
        for (int i = 0; i < 20; i++)
            if (attached[i] == address)
                attached[i] = 0;
    }
    for (unsigned offset : {96, 144, 140, 204, 208, 112, 116}) {
        auto slot = memory<uint32_t>(address + offset);
        if (!*slot)
            continue;
        if (offset == 204 || offset == 208) {
            *memory<int32_t>(*slot + 44) = dfs_particleRate(localPlayers(), 0);
            *memory<uint32_t>(*slot + 20) = 0;
        } else
            guestCall(offset == 112 || offset == 116 ? globals.particleFree : globals.propDelete,
                      *slot);
        *slot = 0;
    }
    auto links = [&](int32_t i) {
        return i < 0 ? nullptr
                     : memory<BulletLinks>(word(globals.bullets) + 4 + (uint32_t)i * BulletStride);
    };
    dfs_unlinkBullet(node, links(node->prev), links(node->next),
                     memory<int32_t>(globals.head + arg(1) * 4),
                     memory<int32_t>(globals.tail + arg(1) * 4));
}

RoomView *Call::views(uint32_t player, uint32_t room, uint32_t n) {
    return memory<RoomView>(word(globals.roomdata + player * 4) + room * sizeof(RoomView), n);
}
void Call::isroomvisible() {
    result(dfs_visible(views(word(word(globals.currentplayer)), arg(0), 1)));
}
void Call::isRoomVisibleByAnyPlayer() {
    int32_t players = word(globals.local_count);
    for (int i = 0; i < players; i++)
        if (dfs_visible(views(i, arg(0), 1)))
            return result(1);
    result(0);
}
void Call::bgIsAnyRoomsVisibleByPlayer() {
    int32_t n = word(globals.bgNumRooms);
    result(n > 0 && dfs_anyVisible(views(arg(1), 1, n), memory<int32_t>(arg(0), n), n));
}
WorldRoom *Call::rooms(int n) {
    return memory<WorldRoom>(word(globals.levelrooms) + sizeof(WorldRoom), n);
}
void Call::bgRoomBBIntersectionNumRooms() {
    int32_t n = word(globals.bgNumRooms);
    if (n <= 0)
        return result(0);
    auto box = memory<float>(arg(0), 6);
    result(dfs_roomIntersections(rooms(n), n, box, box + 3, nullptr));
}
void Call::bgCalcRoomArray() {
    int32_t n = word(globals.bgNumRooms);
    if (n <= 0)
        return;
    float min[] = {ctx->f[12], ctx->f[14], ctx->f[16]},
          max[] = {ctx->f[13], ctx->f[15], ctx->f[17]};
    dfs_roomIntersections(rooms(n), n, min, max, memory<int32_t>(arg(0), n));
}
