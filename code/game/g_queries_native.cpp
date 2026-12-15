// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
#include "g_queries.h"

namespace {
uint32_t resource(const Call &c, unsigned field) {
    return c.memory<WorldRoom>(c.word(c.globals.levelrooms) + c.arg(0) * sizeof(WorldRoom))
        ->resources[field];
}

int intersections(const Call &c, QueryBox kind) {
    int count = 0, n = c.word(c.globals.bgNumRooms);
    auto query = c.memory<SceneBounds>(c.arg(0));
    for (int i = 1; i <= n; ++i) {
        uint32_t p =
            kind == RoomBox
                ? c.word(c.globals.levelrooms) + i * sizeof(WorldRoom) + offsetof(WorldRoom, min)
                : c.word(c.globals.roombb) + i * 48 + (kind == WallBox ? 24 : 0);
        if (dfs_intersects(c.memory<SceneBounds>(p), query, kind)) {
            *c.memory<int32_t>(c.arg(1) + 4 * count++) = i;
            if (uint32_t(count) == c.arg(2))
                break;
        }
    }
    return count;
}

void modelview(Call &c, uint32_t source, unsigned mode) {
    auto &pos = *c.memory<uint32_t>(c.globals.animMTX_stackpos);
    auto &offset = *c.memory<uint32_t>(c.globals.animMTX_offset);
    auto base = c.globals.animMTX + pos * 64;
    auto out = c.memory<Call::Row>(base + ((mode & 3) ? 64 : 0), 4);
    auto in = c.memory<Call::Row>(source, 4);
    if (mode & 2)
        dfs_modelview(out, c.memory<Call::Row>(base, 4), in);
    else
        std::memmove(out, in, 64);
    if (mode & 1) {
        ++pos;
        offset = 0;
    } else if (mode & 2)
        offset = 1;
}

int matches(const Call &c, int slot) {
    auto chr = c.arg(0), id = c.arg(1), sub = c.word(chr + 352), cur = c.word(chr + 32);
    if ((slot || sub) && !c.word(sub + 8) && (id - 3 < 11 || id - 113 < 11))
        id += c.word(chr + 344) * 11;
    if (id - 443 < 32 && c.word(c.word(cur + 88) + 12) == 1)
        id += 38;
    return (slot != 2 && c.word(cur + 96) == id) || (slot != 1 && c.word(cur + 160) == id);
}

void textures(Call &c, uint32_t base, uint32_t index, uint32_t offset) {
    auto part = base + index * 80;
    for (int field : {8, 12}) {
        auto p = c.word(part + field);
        for (; p && int32_t(c.word(p + 20)) >= 0; p += 24) {
            auto &value = *c.memory<uint32_t>(p);
            if (int32_t(value) >= 0)
                value += offset;
        }
    }
    auto header = c.memory<int8_t>(part, 5);
    if (header[3] >= 0 && header[0] != 3)
        textures(c, base, header[3], offset);
    if (header[4] >= 0)
        textures(c, base, header[4], offset);
}
void setTextureList(Call &c, uint32_t model, uint32_t list, uint32_t offset) {
    textures(c, model - c.word(model) * 80, 0, offset);
    *c.memory<uint32_t>(model + 12) = list;
}
} // namespace

void Call::bgTileSetRoomNums() {
    auto tile = arg(0), base = word(tile + 32);
    int portals = word(tile + 20), volumes = word(tile + 28), rooms = word(tile + 16);
    for (int i = 1; i <= portals; ++i) {
        auto pair = memory<uint32_t>(word(word(tile + 4) + 4 * i), 2);
        for (int j = 0; j < 2; ++j)
            if (int32_t(pair[j]) >= 0)
                pair[j] += base;
    }
    for (int i = 0; i < volumes; ++i)
        *memory<uint32_t>(word(tile + 12) + 44 * i + 4) += base;
    for (int i = 0; i < rooms; ++i) {
        auto model = word(word(tile) + (i + 1) * sizeof(WorldRoom));
        *memory<uint32_t>(globals.proptable + (513 + base + i) * 28 + 4) = model;
        *memory<uint16_t>(globals.roomseals + (base + i) * 2) = *memory<uint16_t>(tile + 52);
    }
}
void Call::bgTileSetTextureNums() {
    auto tile = arg(0), offset = word(tile + 40);
    int n = word(tile + 16);
    for (int i = 1; i <= n; ++i) {
        auto room = memory<WorldRoom>(word(tile) + i * sizeof(WorldRoom));
        setTextureList(*this, room->resources[0], word(globals.leveltextures), offset);
        if (room->resources[4])
            for (auto p = room->resources[4]; auto glass = word(p); p += 4)
                *memory<uint32_t>(glass + 4) += offset;
    }
}

void Call::bgRoomGetLevel() {
    result(views(word(word(globals.currentplayer)), arg(0), 1)->level);
}
void Call::bgGetFloors() {
    result(resource(*this, 2));
}
void Call::bgGetWalls() {
    result(resource(*this, 3));
}
void Call::bgGetGlass() {
    result(resource(*this, 4));
}
void Call::bgRoomBBIntersection() {
    result(intersections(*this, RoomBox));
}
void Call::bgFloorBBIntersection() {
    result(intersections(*this, FloorBox));
}
void Call::bgFloorBBIntersectionXZ() {
    result(intersections(*this, FloorXZ));
}
void Call::bgWallBBIntersection() {
    result(intersections(*this, WallBox));
}
void Call::bgGetVolume() {
    int n = word(globals.bgNumVolumes);
    auto p = word(globals.levelvolumes);
    for (int i = 0; i < n; ++i, p += 44)
        if (word(p) == arg(0))
            return result(p);
    result(0);
}

void Call::bgPortalBBIntersection() {
    int n = word(globals.bgNumPortals), limit = arg(2), count = 0;
    auto query = memory<SceneBounds>(arg(0));
    for (int i = 1; i <= n && count < limit; ++i) {
        if (!dfs_intersects(memory<SceneBounds>(word(globals.portaldata) + i * 48), query, RoomBox))
            continue;
        auto pair = memory<uint32_t>(word(word(globals.levelportals) + i * 4), 2);
        int previous = count;
        for (int k = 0; k < 2 && count < limit; ++k) {
            int j = 0;
            while (j < previous && word(arg(1) + 4 * j) != pair[k])
                ++j;
            if (j == previous)
                *memory<uint32_t>(arg(1) + 4 * count++) = pair[k];
        }
    }
    result(count);
}
void Call::bgGetNeighbours() {
    auto list = resource(*this, 1);
    int n = word(list), limit = arg(2), count = 0;
    for (int i = 0; i < n && i < limit; ++i) {
        auto portal = word(word(globals.levelportals) + word(list + 4 + 4 * i) * 4);
        auto other = word(portal) == arg(0) ? word(portal + 4) : word(portal);
        int j = 0;
        while (j < count && word(arg(1) + j * 4) != other)
            ++j;
        if (j == count)
            *memory<uint32_t>(arg(1) + count++ * 4) = other;
    }
    result(count);
}

void Call::moveFindFloorHeight() {
    float best = *memory<float>(globals.lastfloorheight - 4);
    uint32_t selected = 0;
    auto pos = point(2);
    for (auto p = arg(0); auto floor = word(p); p += 4) {
        auto mask = *memory<uint16_t>(floor + 4);
        if (mask && !(mask & arg(1)))
            continue;
        bool flat = word(floor + 4) & 0x100000;
        auto n = word(floor);
        auto verts = memory<float[3]>(floor + 8, n);
        if (!n || (flat && !(verts[0][1] < pos[1])) || !dfs_insideFloor(verts, n, pos))
            continue;
        if (!flat && n < 3)
            verts = memory<float[3]>(floor + 8, 3);
        float y =
            flat ? verts[0][1] : move_floor_height(verts[0], verts[1], verts[2], pos[0], pos[2]);
        if (best < y && y < pos[1]) {
            selected = floor;
            best = y;
        }
    }
    if (arg(3))
        *memory<uint32_t>(arg(3)) = selected;
    ctx->f[0] = best;
}

void Call::anim_LoadMatrix() {
    modelview(*this, word(globals.animMTXarray) + 64 * arg(0), 2);
}
void Call::anim_SetMatrixArray() {
    *memory<uint32_t>(globals.animMTXarray) = arg(0);
}
void Call::anim_SetModelview() {
    modelview(*this, arg(0), arg(1));
}
void Call::anim_PopModelview() {
    --*memory<uint32_t>(globals.animMTX_stackpos);
    *memory<uint32_t>(globals.animMTX_offset) = 0;
}
void Call::anim_GetModelview() {
    result(globals.animMTX + 64 * (word(globals.animMTX_stackpos) + word(globals.animMTX_offset)));
}
void Call::curAnim() {
    result(matches(*this, 0));
}
void Call::curAnimSlot1() {
    result(matches(*this, 1));
}
void Call::curAnimSlot2() {
    result(matches(*this, 2));
}
void Call::curAnimComplete() {
    result(word(arg(0) + (word(arg(0) + 160) ? 216 : 152)));
}
void Call::curAnimSpeed() {
    *memory<float>(arg(0) + 140) = ctx->f[12];
}

void Call::obRelocate() {
    int n = word(arg(0));
    if (n > 0)
        dfs_relocateParts(memory<uint32_t[20]>(arg(0) - n * 80u, n), n, arg(1));
}
void Call::partSetTextureOffset() {
    textures(*this, arg(0) - word(arg(0)) * 80, arg(1), arg(2));
}
void Call::obSetTexList() {
    // The caller supplies the offset in a2, which survives the call with index zero.
    setTextureList(*this, arg(0), arg(1), arg(2));
}
void Call::obInstResetOverride() {
    auto fields = memory<uint32_t>(arg(0) + 296, 8);
    fields[0] = globals.overrideStart;
    fields[1] = fields[2] = UINT32_MAX;
    std::memset(fields + 3, 0, 5 * sizeof(uint32_t));
}

void Call::challengeGetSetupNum() {
    result(globals.challengedefs + 64 * arg(0));
}
void Call::challengeGetSetup() {
    result(challenge());
}
void Call::challengeGetScore() {
    result(word(globals.challengescore));
}
uint32_t Call::scoreCondition(uint32_t index) const {
    auto def = globals.challengedefs + 64 * index;
    int n = word(def + 20);
    auto p = word(def + 16);
    for (int i = 0; i < n; ++i, p += 20)
        if (word(p) & 8)
            return p;
    return 0;
}
void Call::challengeGetScoreCondition() {
    result(scoreCondition(arg(0)));
}
void Call::GetChallengeTimeLeft() {
    auto def = challenge();
    int n = word(def + 20);
    auto p = word(def + 16);
    for (int i = 0; i < n; ++i, p += 20)
        if (!word(p + 4))
            return result(word(p + 16) - word(globals.gameframe));
    result(0);
}
void Call::cheatsReset() {
    *memory<uint32_t>(globals.allowedcheats) =
        param(20) & 0x2020 ? 0
                           : dfs_allowedCheats(memory<uint32_t[3]>(globals.cheatdefs, 15),
                                               word(globals.unlockedcheats), param(18));
}
