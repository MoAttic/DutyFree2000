// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
extern "C" {
#include "g_actors.h"
}
#include "g_native.h"
extern "C" {
#include "g_queries.h"
}

/** Named numbers of the actor routines: record offsets, strides, flags and parameter slots. */
namespace {
constexpr int kActorAimAngleOffset = 2972;
constexpr int kActorAngleOffset = 80;
constexpr int kActorBodyOffset = 352;
constexpr int kActorMovingOffset = 484;
constexpr int kActorPadOffset = 684;
constexpr int kActorPositionOffset = 48;
constexpr int kActorTargetOffset = 2788;
constexpr int kBaseEntryBytes = 8;
constexpr int kBitIndexMask = 31;
constexpr int kBodyFallbackPadOffset = 100;
constexpr int kBodyGoalPadOffset = 680;
constexpr int kBodyHomePadOffset = 36;
constexpr int kChallengeBestFlag = 0x10000000;
constexpr int kCheatDefCount = 15;
constexpr int kCheatDefWordCount = 3;
constexpr int kChrSelectCheatFlags = 8199;
constexpr int kClockDayIndex = 5;
constexpr int kClockHourIndex = 3;
constexpr int kClockMonthIndex = 6;
constexpr int kClockYearIndex = 7;
constexpr int kConditionScoreOffset = 12;
constexpr int kFloorsColumnOffset = 8;
constexpr int kMatrixDim = 4;
constexpr int kModeWithBases = 6;
constexpr int kNavPadAngleOffset = 24;
constexpr int kNavPadBytes = 28;
constexpr int kNavPadPositionOffset = 12;
constexpr int kPadHighFlagsMask = 0x180;
constexpr int kPadLinkedFlag = 0x200;
constexpr int kPadLowFlagsMask = 0x60;
constexpr uint32_t kPadOneNoTextOffset = 8u;
constexpr int kPadOneRadiusOffset = 12;
constexpr int kPadPrintFrameBytes = 112;
constexpr int kPadSideFlagsMask = 0x1e0;
constexpr int kParamChallengeIndex = 17;
constexpr int kParamFlagsIndex = 20;
constexpr int kParamModeIndex = 18;
constexpr int kPlayerRecordsOffset = 1400;
constexpr int kPropEntryBytes = 28;
constexpr int kPropFlagsOffset = 24;
constexpr int kPropHandlerBytes = 12;
constexpr int kPropHandlerSlotOffset = 8;
constexpr int kPropHandlerTableOffset = 360;
constexpr int kPropNameOffset = 8;
constexpr int kPropObOffset = 4;
constexpr int kPropWallsFloorsMask = 6;
constexpr int kRecordBytes = 8;
constexpr int kRtcPrintFrameBytes = 32;
constexpr int kScoreFlagTrackLosses = 16;
constexpr int kScoreModeMax = 7;
constexpr int kScoreModeTeams = 3;
constexpr int kSideVectorOffsetBytes = 304;
constexpr int kStatsFrameBytes = 64;
constexpr int kStoryCheatClass = 7;
constexpr int kTargetKind256 = 256;
constexpr int kTargetKind64 = 64;
constexpr int kTargetKind8 = 8;
constexpr int kTargetKindOffset = 8;
constexpr int kWallsFloorsRowBytes = 16;
constexpr uint32_t kActorScoreBytes = sizeof(ActorScore);
constexpr uint32_t kNavLinkBytes = sizeof(NavLink);
constexpr uint32_t kNavPadStride = sizeof(NavPad);
} // namespace

namespace {
/** Aborts with an address error when an actor id is outside the loss table. */
void checkLossIndex(Call &c, uint32_t id) {
    if (id >= sizeof(ActorScore::losses) / sizeof(int16_t)) {
        c.runtime->SignalException(c.ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
}

/** Builds the score board over the local and active characters of the running match. */
ScoreBoard scores(Call &c) {
    const auto count =
        static_cast<int32_t>(c.word(c.globals.local_count) + c.word(c.globals.active_chars));
    if (count > 0) {
        checkLossIndex(c, static_cast<uint32_t>(count - 1));
    }
    return {c.memory<ActorScore>(c.word(c.globals.chrinfo),
                                 count > 0 ? static_cast<uint32_t>(count) : 0u),
            count, c.param(kParamModeIndex), c.param(kParamFlagsIndex)};
}

/** A view of the level pad table with lookups by external reference and by twin search. */
struct Navigation {
    Call &c;
    int count = static_cast<int>(c.word(c.globals.numpads));
    NavPad *pads = count > 0
                       ? c.memory<NavPad>(c.word(c.globals.levelpads), static_cast<uint32_t>(count))
                       : nullptr;
    int lookup(int ref) const {
        return dfs_padIndex(pads, count, ref);
    }
    int twin(const float *pos, unsigned flags, int hall) const {
        const NavTwinQuery query{pos, flags, hall,
                                 *c.memory<float>(c.globals.padOne + kPadOneRadiusOffset)};
        return dfs_twin(pads, count, &query);
    }
};

/** Returns the navigation link record at an index of the level link table. */
NavLink *linkAt(Call &c, uint32_t i) {
    return c.memory<NavLink>(c.word(c.globals.levellinks) + i * kNavLinkBytes);
}
/** Finds the link joining two pads, or minus one when no such link exists. */
int linkIndex(Call &c, int a, int b, bool enabled) {
    const auto n = static_cast<int>(c.word(c.globals.numlinks));
    return n > 0 ? dfs_linkIndex(
                       c.memory<NavLink>(c.word(c.globals.levellinks), static_cast<uint32_t>(n)), n,
                       a, b, enabled)
                 : -1;
}

/** The four facing tests: front of an actor, a pad, an aim target and the side. */
enum Facing { Front, Pad, Aim, Side };
/** Writes whether a target lies inside the forward cone of an actor for one facing kind. */
void facing(Call &c, uint32_t origin, uint32_t target, uint32_t angle, Facing kind) {
    float axis[kVec3Count], matrix[kMatrixDim][kMatrixDim];
    // Side uses the second vector. Each entry loads its own radians constant.
    std::memcpy(
        axis,
        c.memory<float>(c.globals.enemyForward + (kind == Side ? kSideVectorOffsetBytes : 0),
                        kVec3Count),
        sizeof axis);
    float pi = *c.memory<float>(c.globals.enemyPi + static_cast<uint32_t>(kWordBytes * kind));
    dfs_matrixAxis(c.trig(), matrix, 1, *c.memory<float>(angle) * pi / kDegreesPerHalfTurn);
    util_matrixVecRot(matrix, axis);
    c.result(dfs_inCone(c.memory<float>(origin, kVec3Count), c.memory<float>(target, kVec3Count),
                        axis, c.ctx->f[kFpArg0], kind != Side));
}

/** Copies the original walls or floors geometry and parts words to the output pointers. */
void original(Call &c, bool floors) {
    auto row = c.globals.PropWallsFloors + kWallsFloorsRowBytes * c.arg(0) +
               (floors ? kFloorsColumnOffset : 0);
    auto geometry = c.word(row), parts = c.word(row + kWordBytes);
    // Floors and walls have opposite store order for aliased output pointers.
    const auto first = floors ? parts : geometry;
    const auto second = floors ? geometry : parts;
    *c.memory<uint32_t>(c.arg(floors ? 2 : 1)) = first;
    *c.memory<uint32_t>(c.arg(floors ? 1 : 2)) = second;
}
} // namespace

/** Commits the possible hit part as the last hit part. */
void Call::chrConfirmLastHitPart() {
    *memory<uint32_t>(globals.lastHit) = word(globals.possibleHit);
}
/** Returns the last hit part of the character. */
void Call::chrGetLastHitPart() {
    result(word(globals.lastHit));
}
/** Stores the argument as the last hit part of the character. */
void Call::chrSetLastHitPart() {
    *memory<uint32_t>(globals.lastHit) = arg(0);
}
/** Counts the kills of one actor on the score board. */
void Call::chrCountKills() {
    auto board = scores(*this);
    auto actor = memory<ActorScore>(arg(0));
    if (board.flags & kScoreFlagTrackLosses) {
        checkLossIndex(*this, static_cast<uint32_t>(actor->id));
    }
    result(dfs_kills(board, actor));
}
/** Counts the losses of one actor on the score board. */
void Call::chrCountLosses() {
    auto id = word(arg(0));
    checkLossIndex(*this, id);
    result(dfs_losses(scores(*this), static_cast<int>(id)));
}
/** Returns the score of one team from the score board. */
void Call::teamGetScore() {
    auto board = scores(*this);
    if (board.mode == kScoreModeTeams && (board.flags & kScoreFlagTrackLosses)) {
        for (int i = 0; i < board.count; ++i) {
            if (board.rows[i].team == int32_t(arg(0))) {
                checkLossIndex(*this, static_cast<uint32_t>(board.rows[i].id));
            }
        }
    }
    result(dfs_teamScore(board, sarg(0)));
}
/** Returns the score of one character for the current game mode. */
void Call::chrGetScore() {
    auto board = scores(*this);
    if (board.mode < 1 || board.mode > kScoreModeMax) {
        return result(0);
    }
    auto actor = memory<ActorScore>(word(globals.chrinfo) + arg(0) * kActorScoreBytes);
    if (board.mode == kScoreModeTeams && (board.flags & kScoreFlagTrackLosses)) {
        checkLossIndex(*this, static_cast<uint32_t>(actor->id));
    }
    result(dfs_score(board, actor));
}
/** Reads the scale of one character from the character table. */
void Call::chrGetScale() {
    ctx->f[0] = *memory<float>(globals.chrs + globals.scaleStride * (arg(0) + 1) - kWordBytes);
}
/** Returns the head prop a character type uses. */
void Call::chrGetChrHeadPropUse() {
    result(dfs_headProp(arg(0)));
}
/** Returns the head prop of a character type when the cheats make it visible. */
void Call::chrGetChrHeadProp() {
    result(dfs_headVisible(arg(1), cheats()) ? dfs_headProp(arg(0)) : -1);
}

/** Finds the link joining two pads and returns its guest address. */
void Call::findlink() {
    auto base = word(globals.levelpads);
    int i = linkIndex(*this, int32_t(arg(0) - base) / kNavPadBytes,
                      int32_t(arg(1) - base) / kNavPadBytes, true);
    result(i < 0 ? 0u : word(globals.levellinks) + static_cast<uint32_t>(i) * kNavLinkBytes);
}
/** Returns the pad index for an external pad reference. */
void Call::padNumFromExtref() {
    result(Navigation{*this}.lookup(sarg(0)));
}
/** Returns the index of the link joining two pads. */
void Call::padGetLinkNum() {
    Navigation nav{*this};
    int i = linkIndex(*this, nav.lookup(sarg(0)), nav.lookup(sarg(1)), false);
    result(i < 0 ? 0 : i);
}
/** Lists every pad linked to one pad into a guest output array up to a limit. */
void Call::findpadslinked2pad() {
    uint32_t count = 0;
    const uint32_t n = word(globals.numlinks);
    auto append = [&](int pad) { *memory<int32_t>(arg(1) + kWordBytes * count++) = pad; };
    for (uint32_t i = 0; i < n; ++i) {
        auto l = linkAt(*this, i);
        if (l->flags & 1) {
            if (l->from == int32_t(arg(0))) {
                append(l->to);
            }
            if (l->to == int32_t(arg(0)) && !(l->flags & 2)) {
                append(l->from);
            }
        }
        // A bidirectional self link appends both ends before testing the limit.
        if (static_cast<int32_t>(count) >= sarg(2)) {
            break;
        }
    }
    result(count);
}
/** Tells whether a pad pointer refers to a live pad record. */
void Call::padvalid() {
    result(arg(0) && (word(arg(0) + kWordBytes) & 1) && word(arg(0)) != UINT32_MAX);
}
/** Counts the pads that belong to one hall. */
void Call::counthallpads() {
    Navigation nav{*this};
    result(dfs_hallCount(nav.pads, nav.count, sarg(0)));
}
/** Prints the pad flag bits as text through the guest print routine. */
void Call::padFlagsToString() {
    auto p = arg(2);
    for (int32_t n = sarg(1); n > 0; --n) {
        bool bit = (arg(0) >> ((n - 1) & kBitIndexMask)) & 1;
        nestedCall(globals.printString, kPadPrintFrameBytes,
                   {p++, globals.padOne + (bit ? 0u : kPadOneNoTextOffset)});
    }
    result(arg(2));
}
/** Toggles one flag of a pad. */
void Call::padTogglePadFlag() {
    auto &flags = *memory<uint32_t>(arg(0) + kWordBytes);
    flags = flags & arg(1) ? flags & ~arg(1) : flags | arg(1);
}
/** Sets the enabled flag of a navigation link. */
void Call::linkEnable() {
    linkAt(*this, arg(0))->flags |= 1;
}
/** Clears the enabled flag of a navigation link. */
void Call::linkDisable() {
    linkAt(*this, arg(0))->flags &= ~1u;
}
/** Finds the pad that pairs with a position and flag set. */
void Call::findTwinPlugPad() {
    result(Navigation{*this}.twin(point(0), arg(1), sarg(2)));
}
/** Links every tile pad to its opposite twin and counts the new links. */
void Call::padLinkTileSetPads() {
    Navigation nav{*this};
    for (int i = 0; i < nav.count; ++i) {
        auto &p = nav.pads[i];
        if (!(p.flags & kPadSideFlagsMask) || (p.flags & kPadLinkedFlag)) {
            continue;
        }
        auto opposite = ((p.flags & kPadHighFlagsMask) >> 2) | ((p.flags & kPadLowFlagsMask) << 2);
        int j = nav.twin(p.pos, opposite, p.hall);
        if (j < 0) {
            continue;
        }
        auto &count = *memory<uint32_t>(globals.numlinks);
        *linkAt(*this, count++) = {1, i, j, 0, 0};
        nav.pads[j].flags |= kPadLinkedFlag;
        p.flags |= kPadLinkedFlag;
        ++*memory<uint32_t>(globals.numactivehalllinks);
    }
}

/** Returns the index of another enemy standing on a pad. */
void Call::enemyOnPad() {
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
void Call::enemyGetTargetPad() {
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
/** Tests whether a target is in front of an actor. */
void Call::checkInFront() {
    facing(*this, arg(0) + kActorPositionOffset, arg(1), arg(0) + kActorAngleOffset, Front);
}
/** Tests whether a target is in front of a pad. */
void Call::checkInFrontOfPad() {
    auto pad = word(globals.levelpads) + arg(0) * kNavPadStride;
    facing(*this, pad + kNavPadPositionOffset, arg(1), pad + kNavPadAngleOffset, Pad);
}
/** Compares the direction between two points with a limit and returns it. */
void Call::checkInFrontOfDir() {
    float d = dfs_direction(point(0), point(1));
    ctx->f[0] = d > ctx->f[kFpArg0] ? d : -1.0f;
}
/** Tests whether a target is in front of the aim of an actor. */
void Call::checkAimingFront() {
    facing(*this, arg(1) + kActorPositionOffset, arg(0) + kActorPositionOffset,
           word(arg(1) + kActorBodyOffset) + kActorAimAngleOffset, Aim);
}
/** Tests whether a target is to the side of an actor. */
void Call::checkSide() {
    facing(*this, arg(0) + kActorPositionOffset, arg(1), arg(0) + kActorAngleOffset, Side);
}

/** Returns whether the control panel prop is activated. */
void Call::propControlPanelActivated() {
    result(word(globals.controlPanelActivated));
}
/** Returns the original walls geometry of a prop. */
void Call::propGetOriginalWalls() {
    original(*this, false);
}
/** Returns the original floors geometry of a prop. */
void Call::propGetOriginalFloors() {
    original(*this, true);
}
/** Returns the name word of a prop table entry. */
void Call::propGetName() {
    result(word(globals.proptable + kPropEntryBytes * arg(0) + kPropNameOffset));
}
/** Stores the object word of a prop table entry. */
void Call::propSetOb() {
    *memory<uint32_t>(globals.proptable + kPropEntryBytes * arg(0) + kPropObOffset) = arg(1);
}
/** Stores a handler and its argument into a prop handler slot. */
void Call::propSetHandler() {
    auto handler = arg(0) + kPropHandlerTableOffset + kPropHandlerBytes * arg(1);
    *memory<uint32_t>(handler + kPropHandlerSlotOffset) = arg(kArg3);
    *memory<uint32_t>(handler) = arg(2);
}
/** Returns the type word of a prop table entry. */
void Call::getPropType() {
    result(word(globals.proptable + kPropEntryBytes * arg(0)));
}
/** Returns the walls and floors recalculation bits of a prop. */
void Call::propNeedsWallsFloorsCalculating() {
    result(word(globals.proptable + kPropEntryBytes * arg(0) + kPropFlagsOffset) &
           kPropWallsFloorsMask);
}

/** Formats a clock value into the shared time buffer, or the invalid text. */
void Call::rtcFormatTime() {
    auto out = word(globals.rtcBuffer);
    if (arg(0) == UINT32_MAX) {
        nestedCall(globals.printString, kRtcPrintFrameBytes, {out, globals.rtcInvalid});
    } else {
        unsigned char c[kClockBytes];
        dfs_u322clock(c, arg(0));
        nestedCall(globals.printString, kRtcPrintFrameBytes,
                   {out, globals.rtcFormat, c[kClockDayIndex], c[kClockMonthIndex],
                    c[kClockYearIndex], c[kClockHourIndex], c[2], c[1]});
    }
    result(word(globals.rtcBuffer));
}
/** Tells whether the challenge score beats the stored best of the player. */
void Call::challengeIsBestScore() {
    auto player = nestedCall(globals.statsGetPlayer, kStatsFrameBytes, {0});
    if (!(param(kParamFlagsIndex) & kChallengeBestFlag)) {
        return result(0);
    }
    auto record = player + kPlayerRecordsOffset + kRecordBytes * param(kParamChallengeIndex);
    if (!word(record)) {
        return result(1);
    }
    result(dfs_bestScore(word(scoreCondition(param(kParamChallengeIndex)) + kConditionScoreOffset),
                         sword(globals.challengescore), sword(record + kWordBytes)));
}
/** Returns the cheat flags that unlock character selection. */
void Call::cheatsChrSelect() {
    result(kChrSelectCheatFlags);
}
/** Returns the arcade cheats the unlocked set allows. */
void Call::cheatsArcade() {
    result(
        dfs_allowedCheats(memory<uint32_t[kCheatDefWordCount]>(globals.cheatdefs, kCheatDefCount),
                          word(globals.unlockedcheats), 0));
}
/** Returns the story cheats the unlocked set allows. */
void Call::cheatsStory() {
    result(
        dfs_allowedCheats(memory<uint32_t[kCheatDefWordCount]>(globals.cheatdefs, kCheatDefCount),
                          word(globals.unlockedcheats), kStoryCheatClass));
}
