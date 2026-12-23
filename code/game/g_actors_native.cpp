// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_actors.h"
#include "g_native.h"
#include "g_queries.h"

namespace {
void checkLossIndex(Call &c, uint32_t id) {
    if (id >= sizeof(ActorScore::losses) / sizeof(int16_t)) {
        c.runtime->SignalException(c.ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
}

ScoreBoard scores(Call &c) {
    int count = c.word(c.globals.local_count) + c.word(c.globals.active_chars);
    if (count > 0)
        checkLossIndex(c, count - 1);
    return {c.memory<ActorScore>(c.word(c.globals.chrinfo), count > 0 ? count : 0), count,
            c.param(18), c.param(20)};
}

struct Navigation {
    Call &c;
    int count = c.word(c.globals.numpads);
    NavPad *pads = count > 0 ? c.memory<NavPad>(c.word(c.globals.levelpads), count) : nullptr;
    int lookup(int ref) const {
        return dfs_padIndex(pads, count, ref);
    }
    int twin(const float *pos, unsigned flags, int hall) const {
        return dfs_twin(pads, count, pos, flags, hall, *c.memory<float>(c.globals.padOne + 12));
    }
};

NavLink *linkAt(Call &c, uint32_t i) {
    return c.memory<NavLink>(c.word(c.globals.levellinks) + i * sizeof(NavLink));
}
int linkIndex(Call &c, int a, int b, bool enabled) {
    int n = c.word(c.globals.numlinks);
    return n > 0
               ? dfs_linkIndex(c.memory<NavLink>(c.word(c.globals.levellinks), n), n, a, b, enabled)
               : -1;
}

enum Facing { Front, Pad, Aim, Side };
void facing(Call &c, uint32_t origin, uint32_t target, uint32_t angle, Facing kind) {
    float axis[3], matrix[4][4];
    // Side uses the second vector. Each entry loads its own radians constant.
    std::memcpy(axis, c.memory<float>(c.globals.enemyForward + (kind == Side ? 304 : 0), 3),
                sizeof axis);
    float pi = *c.memory<float>(c.globals.enemyPi + 4 * kind);
    dfs_matrixAxis(c.trig(), matrix, 1, *c.memory<float>(angle) * pi / 180.0f);
    util_matrixVecRot(matrix, axis);
    c.result(dfs_inCone(c.memory<float>(origin, 3), c.memory<float>(target, 3), axis, c.ctx->f[12],
                        kind != Side));
}

void original(Call &c, bool floors) {
    auto row = c.globals.PropWallsFloors + 16 * c.arg(0) + (floors ? 8 : 0);
    auto geometry = c.word(row), parts = c.word(row + 4);
    // Floors and walls have opposite store order for aliased output pointers.
    *c.memory<uint32_t>(c.arg(floors ? 2 : 1)) = floors ? parts : geometry;
    *c.memory<uint32_t>(c.arg(floors ? 1 : 2)) = floors ? geometry : parts;
}
} // namespace

void Call::chrConfirmLastHitPart() {
    *memory<uint32_t>(globals.lastHit) = word(globals.possibleHit);
}
void Call::chrGetLastHitPart() {
    result(word(globals.lastHit));
}
void Call::chrSetLastHitPart() {
    *memory<uint32_t>(globals.lastHit) = arg(0);
}
void Call::chrCountKills() {
    auto board = scores(*this);
    auto actor = memory<ActorScore>(arg(0));
    if (board.flags & 16)
        checkLossIndex(*this, actor->id);
    result(dfs_kills(board, actor));
}
void Call::chrCountLosses() {
    auto id = word(arg(0));
    checkLossIndex(*this, id);
    result(dfs_losses(scores(*this), id));
}
void Call::teamGetScore() {
    auto board = scores(*this);
    if (board.mode == 3 && (board.flags & 16))
        for (int i = 0; i < board.count; ++i)
            if (board.rows[i].team == int32_t(arg(0)))
                checkLossIndex(*this, board.rows[i].id);
    result(dfs_teamScore(board, arg(0)));
}
void Call::chrGetScore() {
    auto board = scores(*this);
    if (board.mode < 1 || board.mode > 7)
        return result(0);
    auto actor = memory<ActorScore>(word(globals.chrinfo) + arg(0) * sizeof(ActorScore));
    if (board.mode == 3 && (board.flags & 16))
        checkLossIndex(*this, actor->id);
    result(dfs_score(board, actor));
}
void Call::chrGetScale() {
    ctx->f[0] = *memory<float>(globals.chrs + globals.scaleStride * (arg(0) + 1) - 4);
}
void Call::chrGetChrHeadPropUse() {
    result(dfs_headProp(arg(0)));
}
void Call::chrGetChrHeadProp() {
    result(dfs_headVisible(arg(1), cheats()) ? dfs_headProp(arg(0)) : -1);
}

void Call::findlink() {
    auto base = word(globals.levelpads);
    int i = linkIndex(*this, int32_t(arg(0) - base) / 28, int32_t(arg(1) - base) / 28, true);
    result(i < 0 ? 0 : word(globals.levellinks) + i * sizeof(NavLink));
}
void Call::padNumFromExtref() {
    result(Navigation{*this}.lookup(arg(0)));
}
void Call::padGetLinkNum() {
    Navigation nav{*this};
    int i = linkIndex(*this, nav.lookup(arg(0)), nav.lookup(arg(1)), false);
    result(i < 0 ? 0 : i);
}
void Call::findpadslinked2pad() {
    int count = 0, n = word(globals.numlinks);
    auto append = [&](int pad) { *memory<int32_t>(arg(1) + 4 * count++) = pad; };
    for (int i = 0; i < n; ++i) {
        auto l = linkAt(*this, i);
        if (l->flags & 1) {
            if (l->from == int32_t(arg(0)))
                append(l->to);
            if (l->to == int32_t(arg(0)) && !(l->flags & 2))
                append(l->from);
        }
        // A bidirectional self link appends both ends before testing the limit.
        if (count >= int32_t(arg(2)))
            break;
    }
    result(count);
}
void Call::padvalid() {
    result(arg(0) && (word(arg(0) + 4) & 1) && word(arg(0)) != UINT32_MAX);
}
void Call::counthallpads() {
    Navigation nav{*this};
    result(dfs_hallCount(nav.pads, nav.count, arg(0)));
}
void Call::padFlagsToString() {
    auto p = arg(2);
    for (int n = arg(1); n > 0; --n) {
        bool bit = (arg(0) >> ((n - 1) & 31)) & 1;
        nestedCall(globals.printString, 112, {p++, globals.padOne + (bit ? 0u : 8u)});
    }
    result(arg(2));
}
void Call::padTogglePadFlag() {
    auto &flags = *memory<uint32_t>(arg(0) + 4);
    flags = flags & arg(1) ? flags & ~arg(1) : flags | arg(1);
}
void Call::linkEnable() {
    linkAt(*this, arg(0))->flags |= 1;
}
void Call::linkDisable() {
    linkAt(*this, arg(0))->flags &= ~1u;
}
void Call::findTwinPlugPad() {
    result(Navigation{*this}.twin(point(0), arg(1), arg(2)));
}
void Call::padLinkTileSetPads() {
    Navigation nav{*this};
    for (int i = 0; i < nav.count; ++i) {
        auto &p = nav.pads[i];
        if (!(p.flags & 0x1e0) || (p.flags & 0x200))
            continue;
        auto opposite = ((p.flags & 0x180) >> 2) | ((p.flags & 0x60) << 2);
        int j = nav.twin(p.pos, opposite, p.hall);
        if (j < 0)
            continue;
        auto &count = *memory<uint32_t>(globals.numlinks);
        *linkAt(*this, count++) = {1, i, j, 0, 0};
        nav.pads[j].flags |= 0x200;
        p.flags |= 0x200;
        ++*memory<uint32_t>(globals.numactivehalllinks);
    }
}

void Call::enemyOnPad() {
    int n = word(globals.active_chars);
    auto self = word(word(arg(0) + 352));
    for (int i = 0; i < n; ++i)
        if (unsigned(i) != self &&
            word(word(globals.chrinfo) + i * sizeof(ActorScore) + 684) == arg(1))
            return result(i);
    result(0);
}
void Call::enemyGetTargetPad() {
    auto actor = word(arg(0) + 352);
    bool moving = word(actor + 484);
    if (param(18) == 1 && moving)
        return result(word(actor + 684));
    auto target = word(actor + 2788);
    switch (word(target + 8)) {
    case 64:
        return result(moving ? word(actor + 684) : word(word(target + 352) + 36));
    case 1:
        if (param(18) == 6)
            return result(word(globals.bases + 8 * word(globals.currentbase)));
        break;
    case 8:
        return result(word(word(target + 352) + 680));
    case 256:
        return result(word(word(target + 352) + 100));
    }
    result(-1);
}
void Call::checkInFront() {
    facing(*this, arg(0) + 48, arg(1), arg(0) + 80, Front);
}
void Call::checkInFrontOfPad() {
    auto pad = word(globals.levelpads) + arg(0) * sizeof(NavPad);
    facing(*this, pad + 12, arg(1), pad + 24, Pad);
}
void Call::checkInFrontOfDir() {
    float d = dfs_direction(point(0), point(1));
    ctx->f[0] = d > ctx->f[12] ? d : -1.0f;
}
void Call::checkAimingFront() {
    facing(*this, arg(1) + 48, arg(0) + 48, word(arg(1) + 352) + 2972, Aim);
}
void Call::checkSide() {
    facing(*this, arg(0) + 48, arg(1), arg(0) + 80, Side);
}

void Call::propControlPanelActivated() {
    result(word(globals.controlPanelActivated));
}
void Call::propGetOriginalWalls() {
    original(*this, false);
}
void Call::propGetOriginalFloors() {
    original(*this, true);
}
void Call::propGetName() {
    result(word(globals.proptable + 28 * arg(0) + 8));
}
void Call::propSetOb() {
    *memory<uint32_t>(globals.proptable + 28 * arg(0) + 4) = arg(1);
}
void Call::propSetHandler() {
    auto handler = arg(0) + 360 + 12 * arg(1);
    *memory<uint32_t>(handler + 8) = arg(3);
    *memory<uint32_t>(handler) = arg(2);
}
void Call::getPropType() {
    result(word(globals.proptable + 28 * arg(0)));
}
void Call::propNeedsWallsFloorsCalculating() {
    result(word(globals.proptable + 28 * arg(0) + 24) & 6);
}

void Call::rtcFormatTime() {
    auto out = word(globals.rtcBuffer);
    if (arg(0) == UINT32_MAX)
        nestedCall(globals.printString, 32, {out, globals.rtcInvalid});
    else {
        unsigned char c[8];
        dfs_u322clock(c, arg(0));
        nestedCall(globals.printString, 32,
                   {out, globals.rtcFormat, c[5], c[6], c[7], c[3], c[2], c[1]});
    }
    result(word(globals.rtcBuffer));
}
void Call::challengeIsBestScore() {
    auto player = nestedCall(globals.statsGetPlayer, 64, {0});
    if (!(param(20) & 0x10000000))
        return result(0);
    auto record = player + 1400 + 8 * param(17);
    if (!word(record))
        return result(1);
    result(dfs_bestScore(word(scoreCondition(param(17)) + 12), word(globals.challengescore),
                         word(record + 4)));
}
void Call::cheatsChrSelect() {
    result(8199);
}
void Call::cheatsArcade() {
    result(dfs_allowedCheats(memory<uint32_t[3]>(globals.cheatdefs, 15),
                             word(globals.unlockedcheats), 0));
}
void Call::cheatsStory() {
    result(dfs_allowedCheats(memory<uint32_t[3]>(globals.cheatdefs, 15),
                             word(globals.unlockedcheats), 7));
}
