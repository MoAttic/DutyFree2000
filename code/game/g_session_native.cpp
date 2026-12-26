// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
#include "sys/sys_controls.h"
extern "C" {
#include "g_environment.h"
#include "g_session.h"
}
#include <algorithm>
#include <cstddef>

/** Named numbers of the session routines: registers, record sizes, slots and frame sizes. */
namespace {
constexpr int kActorBodyOffset = 352;
constexpr int kActorGunOffset = 260;
constexpr int kActorInfoOffset = 64;
constexpr int kActorMineSlotsOffset = 4544;
constexpr int kActorMovingOffset = 484;
constexpr int kBodyGunSlotsOffset = 268;
constexpr int kCardCount = 8;
constexpr uint32_t kCardFlagsMask = 6u;
constexpr int kCardLast = 7;
constexpr int kCardRequestEntrySpace = 8;
constexpr int kCardRequestFormat = 6;
constexpr int kDmaTagEndValue = 96;
constexpr int kDmaTagFlagByteOffset = 3;
constexpr int kFlashFlagsOffset = 292;
constexpr int kFrontWindowCountOffset = 20;
constexpr int kGameStateDemoEnd = 5;
constexpr int kGunInfoOffset = 64;
constexpr int kGunSlotBytes = 108;
constexpr int kHandFrameBytes = 48;
constexpr int kInfoFlagsPointerOffset = 32;
constexpr int kLevelEntryBytes = 8;
constexpr int kLocalPlayerLast = 3;
constexpr int kLocalPlayerMax = 4;
constexpr int kMcseqPollState = 23;
constexpr int kMemcardFileBytes = 0xb790;
constexpr int kMemcardFileHeaderBytes = 8;
constexpr int kMemdbLargeBytes = 0x200000;
constexpr int kMemdbMediumBytes = 0x40000;
constexpr int kMemdbStaticBytes = 10240;
constexpr int kMineGun = 19;
constexpr int kMineSlotCount = 20;
constexpr uint32_t kMuzzleFlashClearMask = 3u;
constexpr uint32_t kSignonBytes = sizeof(Signon);
constexpr uint32_t kSignonSettingsOffset = offsetof(Signon, settings);
/** The control option flags of a profile, and the two bits the host decides. */
constexpr uint32_t kSignonControlsOffset = offsetof(Signon, preferences) + sizeof(uint16_t);
constexpr uint16_t kControlInvertLook = 1;
constexpr uint16_t kControlLookAhead = 8;
constexpr int kNestedFrameBytes = 32;
constexpr int kNoAutoAimGunA = 6;
constexpr int kNoAutoAimGunB = 17;
constexpr int kRetraceCountOffset = 44;
constexpr int kRetraceIntervalMask = 127;
constexpr int kRetraceModeOffset = 36;
constexpr int kRightHandBlockedFlag = 0x800;
constexpr int kRoomLightBytes = 28;
constexpr uint32_t kRoomLightColourMask = 0xffffff00u;
constexpr int kRoomLightColourOffset = 20;
constexpr int kRoomLightInitialBytes = 24;
constexpr int kRoomLightIntensityMask = 255;
constexpr int kSignonFileSlots = 16;
constexpr int kSignonInfoWords = 288;
constexpr int kSignonSlots = 144;
constexpr int kSmallFrameBytes = 16;
constexpr int kTimeMakeCountOffset = 28;
constexpr int kTimeMakeModeOffset = 16;
constexpr int kTimerCountRegister = 0x10000800;
constexpr int kTimerModeRegister = 0x10000810;
constexpr int kTimerModeValue = 131;
constexpr int kTimerRecordBytes = 24;
constexpr int kUnlockDefBytes = 16;
constexpr int kZoomBoxBytes = 40;
} // namespace

namespace {
/** A taken loop back edge is a scheduler checkpoint in the recompiled guest. */
GuestLoop guestLoop(Call &c) {
    return {c.runtime,
            [](void *runtime) { static_cast<PS2Runtime *>(runtime)->eeCheckpointDue(); }};
}
/** Rewrites the timer mode and count registers through stores that carry the right program counter.
 */
void resetCounter(Call &c, uint32_t modeOffset, uint32_t countOffset) {
    // MMIO traces include the PC of the store, including the return delay slot.
    auto entry = c.ctx->pc & kPhysicalAddressMask;
    c.ctx->pc = entry + modeOffset;
    c.runtime->Store32(c.ram, c.ctx, kTimerModeRegister, kTimerModeValue);
    c.ctx->pc = entry + countOffset;
    c.runtime->Store32(c.ram, c.ctx, kTimerCountRegister, 0);
}
/** Returns a reference to the muzzle flash flags of a gun info record. */
uint16_t &flashFlags(Call &c, uint32_t info) {
    return *c.memory<uint16_t>(c.word(info + kInfoFlagsPointerOffset) + kFlashFlagsOffset);
}
/** Tells whether a hand of an actor can hold a gun. */
bool handAble(Call &c, bool right) {
    if (!c.word(c.arg(0) + kActorMovingOffset)) {
        return true;
    }
    return right &&
           !(c.word(c.globals.game_params + kGameParamsFlagsOffset) & kRightHandBlockedFlag);
}
/** Tells whether a hand of an actor currently holds a usable gun. */
bool handActive(Call &c, bool right) {
    auto target = right ? c.session().gunRightHandAble : c.session().gunLeftHandAble;
    return c.nestedCall(target, kNestedFrameBytes, {c.arg(0)}) &&
           c.comboField(c.word(c.arg(0) + kActorGunOffset), right ? 2 : 1) != -1;
}
/** Starts a memory card request and clears its result. */
void cardRequest(Call &c, uint32_t state) {
    c.slot(c.session().mcardstate) = state;
    c.slot(c.session().mcardresult) = 0;
}
/** Returns the zoom box the call names. */
ZoomBox *box(Call &c) {
    return c.memory<ZoomBox>(c.session().zoomboxes + kZoomBoxBytes * c.arg(0));
}
} // namespace
/** Turns on the muzzle flash of a character. */
void Call::chrMuzzleFlash() {
    flashFlags(*this, word(arg(0) + kActorInfoOffset)) |= 1;
}
/** Turns off the muzzle flash of a character gun. */
void Call::gunChrMuzzleOff() {
    auto chr = word(arg(0) + kActorBodyOffset);
    auto info = word(chr + kBodyGunSlotsOffset + (arg(1) ? 0 : kGunSlotBytes) + kGunInfoOffset);
    if (info) {
        flashFlags(*this, info) &= static_cast<uint16_t>(~kMuzzleFlashClearMask);
    }
}
/** Tells whether a gun stays selected with no ammunition left. */
void Call::gunShouldKeepWithNoAmmo() {
    result(arg(1) == kMineGun &&
           dfs_hasMines(guestLoop(*this),
                        memory<uint32_t>(arg(0) + kActorMineSlotsOffset, kMineSlotCount)));
}
/** Tells whether the actor still has mines to detonate. */
void Call::gunCanDetonateMines() {
    result(dfs_hasMines(guestLoop(*this),
                        memory<uint32_t>(arg(0) + kActorMineSlotsOffset, kMineSlotCount)));
}
/** Tells whether the left hand can hold a gun. */
void Call::gunLeftHandAble() {
    result(handAble(*this, false));
}
/** Tells whether the right hand can hold a gun. */
void Call::gunRightHandAble() {
    result(handAble(*this, true));
}
/** Tells whether the left hand holds a usable gun. */
void Call::gunLeftHandActive() {
    result(handActive(*this, false));
}
/** Tells whether the right hand holds a usable gun. */
void Call::gunRightHandActive() {
    result(handActive(*this, true));
}
/** Tells whether both hands hold usable guns. */
void Call::gunBothHandsActive() {
    auto left = nestedCall(session().gunLeftHandActive, kHandFrameBytes, {arg(0)});
    auto right = nestedCall(session().gunRightHandActive, kHandFrameBytes, {arg(0)});
    result(left && right);
}
/** Tells whether the gun type of an actor uses auto aim. */
void Call::gunDoesAutoAim() {
    auto type = arg(0) ? word(arg(0) + kActorGunOffset) : 0;
    result(type != kNoAutoAimGunA && type != kNoAutoAimGunB);
}

/** Returns the current game status word. */
void Call::statsGet() {
    result(word(session().curgamestatus));
}
/** Returns the settings record of the current signon. */
void Call::settingsGet() {
    result(word(session().signonarray) +
           nestedCall(session().signonGet, kSmallFrameBytes, {0}) * kSignonBytes +
           kSignonSettingsOffset);
}
/** Clears a new settings pointer. */
void Call::settingsNew() {
    slot(arg(0)) = 0;
}
/** Counts the free signon slots of a file. */
void Call::signonFileGetFree() {
    result(dfs_signonCount(guestLoop(*this), memory<Signon>(arg(0), kSignonFileSlots),
                           kSignonFileSlots, 1));
}
/** Counts the free signon slots of the live table. */
void Call::signonGetFree() {
    result(dfs_signonCount(guestLoop(*this),
                           memory<Signon>(word(session().signonarray), kSignonSlots), kSignonSlots,
                           1));
}
/** Counts the used signon slots of a file. */
void Call::signonFileCount() {
    result(dfs_signonCount(guestLoop(*this), memory<Signon>(arg(0), kSignonFileSlots),
                           kSignonFileSlots, 0));
}
/** Returns the size of a signon file on the memory card. */
void Call::signonFileSize() {
    result(nestedCall(session().memcardFileSize, kSmallFrameBytes, {kMemcardFileBytes}));
}
/** Counts the used signon slots of the live table. */
void Call::signonCount() {
    result(dfs_signonCount(guestLoop(*this),
                           memory<Signon>(word(session().signonarray), kSignonSlots), kSignonSlots,
                           0));
}
/** Counts the memory profiles of the live signon table. */
void Call::signonMemCount() {
    result(dfs_memoryProfiles(guestLoop(*this),
                              memory<Signon>(word(session().signonarray), kSignonSlots),
                              memory<uint32_t>(session().signoninfo, kSignonInfoWords)));
}
/** Stores the signon slot of a player. A sign on also takes the host control choices: the host
 *  alone inverts the look, so the guest bit is cleared, and Auto Lookahead follows its setting. */
void Call::signonSet() {
    slot(session().playersignon + arg(0) * kWordBytes) = arg(1);
    const auto profile = static_cast<int32_t>(arg(1));
    if (profile < 0 || profile >= kSignonSlots) {
        return;
    }
    auto *flags =
        memory<uint16_t>(word(session().signonarray) +
                         static_cast<uint32_t>(profile) * kSignonBytes + kSignonControlsOffset);
    dfs_controlFlag(flags, kControlInvertLook, 0);
    dfs_controlFlag(flags, kControlLookAhead, g_auto_lookahead ? 1 : 0);
}
/** Returns the signon slot of a player. */
void Call::signonGet() {
    result(word(session().playersignon + arg(0) * kWordBytes));
}
/** Tells whether a character is playable or unlocked. */
void Call::chrPlayable() {
    auto def = session().unlock_playable_chrs + kUnlockDefBytes * arg(0);
    result(word(def) && *memory<uint8_t>(session().pcarray + 1)
               ? 1
               : nestedCall(session().unlockedEx, kSmallFrameBytes, {def, 0}));
}
/** Tells whether challenge mode is unlocked. */
void Call::challengeModeAvail() {
    result(nestedCall(session().unlockedEx, kSmallFrameBytes, {session().unlock_challengemode, 0}));
}
/** Returns the header of the demo. */
void Call::demoGetHeader() {
    result(word(session().demoheader));
}
/** Sets the game state to the end of the demo. */
void Call::demoEnd() {
    slot(session().gamestate) = kGameStateDemoEnd;
}

/** Closes the memory card window if it is open. */
void Call::mcseqWindowClose() {
    auto &opened = *memory<uint8_t>(session().mcseq_windowopened);
    if (opened) {
        --slot(word(globals.front) + kFrontWindowCountOffset);
    }
    opened = 0;
}
/** Returns the clusters a save needs. */
void Call::mcseqGetRequiredSpace() {
    result(word(session().useclusters));
}
/** Returns the result of the memory card sequence. */
void Call::mcseqGetResult() {
    result(word(session().mcseq_result));
}
/** Stores the controller the memory card sequence listens to. */
void Call::mcseqController() {
    slot(session().mcseq_controller) = arg(0);
}
/** Appends an extra option to the memory card sequence. */
void Call::mcseqAddOption() {
    auto &count = slot(session().mcseq_extras);
    slot(session().mcseq_extra + kWordBytes * count++) = arg(0);
}
/** Advances the memory card poll once a card is selected. */
void Call::mcseqPollLoop() {
    bool selected = word(session().mcseq_curcard) != UINT32_MAX;
    slot(session().mcseq_pollcount) = !selected;
    if (selected) {
        slot(session().mcseq_state) = kMcseqPollState;
        slot(session().pollcounter) = globals.frameRate;
    }
}
/** Returns the memory card poll count. */
void Call::mcseqPollCount() {
    result(word(session().mcseq_pollcount));
}
/** Marks every memory card as unchecked and clears the current card. */
void Call::mcseqUnvalidateCards() {
    auto cards = memory<uint32_t>(session().mcseq_cards, kCardCount);
    for (int i = kCardLast; i >= 0; --i) {
        cards[i] = 1;
        if (i && runtime->eeCheckpointDue()) {
            return;
        }
    }
    slot(session().mcseq_curcard) = UINT32_MAX;
    slot(session().mcseq_flags) &= ~kCardFlagsMask;
}
/** Returns the current memory card. */
void Call::mcseqGetCurCard() {
    result(word(session().mcseq_curcard));
}
/** Selects a memory card and marks it as checked. */
void Call::mcseqSetCurCard() {
    slot(session().mcseq_cards + kWordBytes * arg(0)) = 1;
    slot(session().mcseq_flags) &= ~kCardFlagsMask;
    slot(session().mcseq_curcard) = arg(0);
}
/** Counts the memory cards that are present. */
void Call::mcseqGetNumCards() {
    result(dfs_cardCount(guestLoop(*this), memory<int32_t>(session().mcseq_cards, kCardCount)));
}
/** Resets the memory card sequence. */
void Call::mcseqMake() {
    nestedCall(session().mcseqUnvalidateCards, kSmallFrameBytes, {});
    *memory<uint8_t>(session().mcseq_windowopened) = 0;
    slot(session().mcseq_controller) = 0;
    slot(session().mcseq_extras) = 0;
}
/** Returns the clusters the icon files need. */
void Call::mcardIconClusters() {
    result(dfs_iconClusters(word(session().iconfilesize + kWordBytes * arg(0)), sys().earlyUS));
}
/** Starts a check of the memory cards. */
void Call::mcardCheckCards() {
    slot(session().checkcards_cards_array) = arg(0);
    slot(session().checkcards_free_array) = arg(1);
    slot(session().checkcards_state_array) = arg(2);
    cardRequest(*this, 1);
}
/** Selects the port and slot of a memory card. */
void Call::mcardSelectCard() {
    slot(session().port) = arg(0);
    slot(session().slot) = arg(1);
}
/** Starts a format of the memory card. */
void Call::mcardFormat() {
    cardRequest(*this, kCardRequestFormat);
}
/** Starts a query of the free entries and space of a memory card. */
void Call::mcardGetEntSpace() {
    slot(session().getentspace_path) = arg(0);
    slot(session().getentspace_retval) = arg(1);
    cardRequest(*this, kCardRequestEntrySpace);
}
/** Returns the result of the last memory card request. */
void Call::mcardGetResult() {
    result(word(session().mcardresult));
}
/** Returns the size of a memory card file with its header. */
void Call::memcardFileSize() {
    result(arg(0) + kMemcardFileHeaderBytes);
}
/** Tells the game that the link is ready to tick. */
void Call::ilinkOKToTick() {
    result(1);
}
/** Returns the number of local players on the link. */
void Call::ilinkGetNumLocalPlayers() {
    result(word(globals.local_count));
}
/** Returns the first local player number on the link. */
void Call::ilinkGetStartLocalPlayerNum() {
    result(0);
}
/** Tells the game that this is not a linked game. */
void Call::ilinkIsILinkGame() {
    result(0);
}

/** Sizes and resets the memory debug buffers. */
void Call::memdbRestart() {
    auto &s = session();
    bool dynamic = arg(0) - 1 < 2;
    const uint32_t dynamic_size = arg(0) == 2 ? kMemdbLargeBytes : kMemdbMediumBytes;
    uint32_t size = dynamic ? dynamic_size : kMemdbStaticBytes;
    auto base = dynamic ? word(s.memdbbuffer) : s.dbuf;
    slot(s.buflen) = size;
    slot(s.curbuf) = slot(s.curbufat) = base;
    slot(s.lastbuf) = base + size;
}
/** Swaps the memory debug buffers for the next frame. */
void Call::memdbTick() {
    auto &s = session();
    slot(s.printfree) = 0;
    std::swap(slot(s.curbuf), slot(s.lastbuf));
    slot(s.curbufat) = word(s.curbuf);
}
/** Hands out space from the memory debug buffer. */
void Call::memdbAlloc() {
    auto &p = slot(session().curbufat);
    result(p);
    p += arg(0);
    slot(session().dballoc) += arg(0);
}
/** Marks the memory debug buffer as free to print. */
void Call::memdbPrintFree() {
    slot(session().printfree) = 1;
}
/** Clears the timer count. */
void Call::timerRestart() {
    slot(session().numtimers) = 0;
}
/** Clears the timer count through the restart routine. */
void Call::timerReset() {
    timerRestart();
}
/** Releases one timer by moving the last timer into its place. */
void Call::timerRelease() {
    auto &count = slot(session().numtimers);
    if (arg(0) != count - 1) {
        auto record = [&](uint32_t i) {
            return memory<uint8_t>(session().timers + kTimerRecordBytes * i, kTimerRecordBytes);
        };
        std::memcpy(record(arg(0)), record(count - 1), kTimerRecordBytes);
    }
    --count;
}
/** Sets up the hardware timer registers. */
void Call::timeMake() {
    resetCounter(*this, kTimeMakeModeOffset, kTimeMakeCountOffset);
}
/** Resets the hardware timer once every retrace interval. */
void Call::timeTickRetrace() {
    if (!(++slot(session().framenum) & kRetraceIntervalMask)) {
        resetCounter(*this, kRetraceModeOffset, kRetraceCountOffset);
    }
}

/** Starts a zoom box on a rectangle. */
void Call::zoomboxInit() {
    dfs_zoomboxInit(box(*this), memory<BoxRect>(arg(1)), sarg(2));
}
/** Moves a zoom box to a rectangle. */
void Call::zoomboxSet() {
    dfs_zoomboxSet(box(*this), memory<BoxRect>(arg(1)), sarg(2));
}
/** Advances a zoom box by one frame. */
void Call::zoomboxTick() {
    dfs_zoomboxTick(box(*this));
}
/** Counts the front end levels while giving the scheduler its checkpoints. */
void Call::frontredReset() {
    auto &count = slot(session().numlevels);
    for (count = 0; word(session().levels + kLevelEntryBytes * count); ++count) {
        if (count && runtime->eeCheckpointDue()) {
            return;
        }
    }
}
/** Tells whether the fisheye effect is on for the current player. */
void Call::ipIsFisheyeOn() {
    result(word(session().ipfisheye + kWordBytes * word(word(globals.currentplayer))));
}
/** Clears the image processing effects of every local player. */
void Call::ipTick() {
    auto &s = session();
    for (unsigned i = 0; i < kLocalPlayerMax; ++i) {
        for (auto p : {s.ipdefocus, s.ipinvert, s.ipblur, s.ipfisheye, s.ipviewzb}) {
            slot(p + kWordBytes * i) = 0;
        }
        if (i < kLocalPlayerLast && runtime->eeCheckpointDue()) {
            return;
        }
    }
}
/** Clears the room light list unless the level restarts. */
void Call::roomlightEnd() {
    if (!word(sys().restart)) {
        slot(session().roomlights) = 0;
    }
}
/** Reads the initial colour and the current intensity of a room light. */
void Call::roomlightGetRoomColourIntensity() {
    auto initial = word(session().roomlightinitial);
    if (initial) {
        slot(arg(1)) =
            word(initial + kRoomLightInitialBytes * (arg(0) - 1) + kRoomLightColourOffset) &
            kRoomLightColourMask;
        slot(arg(2)) =
            memory<RoomLight>(word(session().roomlights) + kRoomLightBytes * arg(0))->cur &
            kRoomLightIntensityMask;
    }
    result(initial != 0);
}
/** Sets the mode, speed, phase and colours of a room light. */
void Call::roomlightSet() {
    auto &light = *memory<RoomLight>(word(session().roomlights) + kRoomLightBytes * arg(0));
    light.mode = arg(1);
    light.speed = ctx->f[kFpArg0];
    light.phase = ctx->f[kFpArg1];
    light.col1 = arg(2);
    light.col2 = arg(kArg3);
}
/** Stores the fixed colour of the display list. */
void Call::dlSetFixedRGBA() {
    slot(session().fixed_rgba) = arg(0);
}
/** Saves the current DMA tag and sets a new one. */
void Call::dlPushDmaTag() {
    slot(session().pushgfxtag) = word(session().gfxtag);
    slot(session().gfxtag) = arg(0);
}
/** Ends the current DMA tag and restores the saved one. */
void Call::dlPopDmaTag() {
    auto tag = word(session().gfxtag);
    *memory<uint8_t>(tag + kDmaTagFlagByteOffset) = kDmaTagEndValue;
    slot(tag + kWordBytes) = 0;
    slot(session().gfxtag) = word(session().pushgfxtag);
    *memory<uint16_t>(tag) = 0;
    slot(session().pushgfxtag) = 0;
}
