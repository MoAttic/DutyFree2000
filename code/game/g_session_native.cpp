// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
#include "g_session.h"
#include <algorithm>
#include <cstddef>

namespace {
// A taken loop back edge is a scheduler checkpoint in the recompiled guest.
GuestLoop guestLoop(Call &c) {
    return {c.runtime,
            [](void *runtime) { static_cast<PS2Runtime *>(runtime)->eeCheckpointDue(); }};
}
void resetCounter(Call &c, uint32_t modeOffset, uint32_t countOffset) {
    // MMIO traces include the PC of the store, including the return delay slot.
    auto entry = c.ctx->pc & 0x1fffffffu;
    c.ctx->pc = entry + modeOffset;
    c.runtime->Store32(c.ram, c.ctx, 0x10000810, 131);
    c.ctx->pc = entry + countOffset;
    c.runtime->Store32(c.ram, c.ctx, 0x10000800, 0);
}
uint16_t &flashFlags(Call &c, uint32_t info) {
    return *c.memory<uint16_t>(c.word(info + 32) + 292);
}
bool handAble(Call &c, bool right) {
    return !c.word(c.arg(0) + 484) || (right && !(c.word(c.globals.game_params + 80) & 0x800));
}
bool handActive(Call &c, bool right) {
    auto target = right ? c.session().gunRightHandAble : c.session().gunLeftHandAble;
    return c.nestedCall(target, 32, {c.arg(0)}) &&
           c.comboField(c.word(c.arg(0) + 260), right ? 2 : 1) != -1;
}
void cardRequest(Call &c, uint32_t state) {
    c.slot(c.session().mcardstate) = state;
    c.slot(c.session().mcardresult) = 0;
}
ZoomBox *box(Call &c) {
    return c.memory<ZoomBox>(c.session().zoomboxes + 40 * c.arg(0));
}
} // namespace
void Call::chrMuzzleFlash() {
    flashFlags(*this, word(arg(0) + 64)) |= 1;
}
void Call::gunChrMuzzleOff() {
    auto chr = word(arg(0) + 352);
    auto info = word(chr + 268 + (arg(1) ? 0 : 108) + 64);
    if (info)
        flashFlags(*this, info) &= ~3u;
}
void Call::gunShouldKeepWithNoAmmo() {
    result(arg(1) == 19 && dfs_hasMines(guestLoop(*this), memory<uint32_t>(arg(0) + 4544, 20)));
}
void Call::gunCanDetonateMines() {
    result(dfs_hasMines(guestLoop(*this), memory<uint32_t>(arg(0) + 4544, 20)));
}
void Call::gunLeftHandAble() {
    result(handAble(*this, false));
}
void Call::gunRightHandAble() {
    result(handAble(*this, true));
}
void Call::gunLeftHandActive() {
    result(handActive(*this, false));
}
void Call::gunRightHandActive() {
    result(handActive(*this, true));
}
void Call::gunBothHandsActive() {
    auto left = nestedCall(session().gunLeftHandActive, 48, {arg(0)});
    auto right = nestedCall(session().gunRightHandActive, 48, {arg(0)});
    result(left && right);
}
void Call::gunDoesAutoAim() {
    auto type = arg(0) ? word(arg(0) + 260) : 0;
    result(type != 6 && type != 17);
}

void Call::statsGet() {
    result(word(session().curgamestatus));
}
void Call::settingsGet() {
    result(word(session().signonarray) + nestedCall(session().signonGet, 16, {0}) * sizeof(Signon) +
           offsetof(Signon, settings));
}
void Call::settingsNew() {
    slot(arg(0)) = 0;
}
void Call::signonFileGetFree() {
    result(dfs_signonCount(guestLoop(*this), memory<Signon>(arg(0), 16), 16, 1));
}
void Call::signonGetFree() {
    result(dfs_signonCount(guestLoop(*this), memory<Signon>(word(session().signonarray), 144), 144,
                           1));
}
void Call::signonFileCount() {
    result(dfs_signonCount(guestLoop(*this), memory<Signon>(arg(0), 16), 16, 0));
}
void Call::signonFileSize() {
    result(nestedCall(session().memcardFileSize, 16, {0xb790}));
}
void Call::signonCount() {
    result(dfs_signonCount(guestLoop(*this), memory<Signon>(word(session().signonarray), 144), 144,
                           0));
}
void Call::signonMemCount() {
    result(dfs_memoryProfiles(guestLoop(*this), memory<Signon>(word(session().signonarray), 144),
                              memory<uint32_t>(session().signoninfo, 288)));
}
void Call::signonSet() {
    slot(session().playersignon + arg(0) * 4) = arg(1);
}
void Call::signonGet() {
    result(word(session().playersignon + arg(0) * 4));
}
void Call::chrPlayable() {
    auto def = session().unlock_playable_chrs + 16 * arg(0);
    result(word(def) && *memory<uint8_t>(session().pcarray + 1)
               ? 1
               : nestedCall(session().unlockedEx, 16, {def, 0}));
}
void Call::challengeModeAvail() {
    result(nestedCall(session().unlockedEx, 16, {session().unlock_challengemode, 0}));
}
void Call::demoGetHeader() {
    result(word(session().demoheader));
}
void Call::demoEnd() {
    slot(session().gamestate) = 5;
}

void Call::mcseqWindowClose() {
    auto &opened = *memory<uint8_t>(session().mcseq_windowopened);
    if (opened)
        --slot(word(globals.front) + 20);
    opened = 0;
}
void Call::mcseqGetRequiredSpace() {
    result(word(session().useclusters));
}
void Call::mcseqGetResult() {
    result(word(session().mcseq_result));
}
void Call::mcseqController() {
    slot(session().mcseq_controller) = arg(0);
}
void Call::mcseqAddOption() {
    auto &count = slot(session().mcseq_extras);
    slot(session().mcseq_extra + 4 * count++) = arg(0);
}
void Call::mcseqPollLoop() {
    bool selected = word(session().mcseq_curcard) != UINT32_MAX;
    slot(session().mcseq_pollcount) = !selected;
    if (selected) {
        slot(session().mcseq_state) = 23;
        slot(session().pollcounter) = globals.frameRate;
    }
}
void Call::mcseqPollCount() {
    result(word(session().mcseq_pollcount));
}
void Call::mcseqUnvalidateCards() {
    auto cards = memory<uint32_t>(session().mcseq_cards, 8);
    for (int i = 7; i >= 0; --i) {
        cards[i] = 1;
        if (i && runtime->eeCheckpointDue())
            return;
    }
    slot(session().mcseq_curcard) = UINT32_MAX;
    slot(session().mcseq_flags) &= ~6u;
}
void Call::mcseqGetCurCard() {
    result(word(session().mcseq_curcard));
}
void Call::mcseqSetCurCard() {
    slot(session().mcseq_cards + 4 * arg(0)) = 1;
    slot(session().mcseq_flags) &= ~6u;
    slot(session().mcseq_curcard) = arg(0);
}
void Call::mcseqGetNumCards() {
    result(dfs_cardCount(guestLoop(*this), memory<int32_t>(session().mcseq_cards, 8)));
}
void Call::mcseqMake() {
    nestedCall(session().mcseqUnvalidateCards, 16, {});
    *memory<uint8_t>(session().mcseq_windowopened) = 0;
    slot(session().mcseq_controller) = 0;
    slot(session().mcseq_extras) = 0;
}
void Call::mcardIconClusters() {
    result(dfs_iconClusters(word(session().iconfilesize + 4 * arg(0)), sys().earlyUS));
}
void Call::mcardCheckCards() {
    slot(session().checkcards_cards_array) = arg(0);
    slot(session().checkcards_free_array) = arg(1);
    slot(session().checkcards_state_array) = arg(2);
    cardRequest(*this, 1);
}
void Call::mcardSelectCard() {
    slot(session().port) = arg(0);
    slot(session().slot) = arg(1);
}
void Call::mcardFormat() {
    cardRequest(*this, 6);
}
void Call::mcardGetEntSpace() {
    slot(session().getentspace_path) = arg(0);
    slot(session().getentspace_retval) = arg(1);
    cardRequest(*this, 8);
}
void Call::mcardGetResult() {
    result(word(session().mcardresult));
}
void Call::memcardFileSize() {
    result(arg(0) + 8);
}
void Call::ilinkOKToTick() {
    result(1);
}
void Call::ilinkGetNumLocalPlayers() {
    result(word(globals.local_count));
}
void Call::ilinkGetStartLocalPlayerNum() {
    result(0);
}
void Call::ilinkIsILinkGame() {
    result(0);
}

void Call::memdbRestart() {
    auto &s = session();
    bool dynamic = arg(0) - 1 < 2;
    uint32_t size = dynamic ? (arg(0) == 2 ? 0x200000 : 0x40000) : 10240;
    auto base = dynamic ? word(s.memdbbuffer) : s.dbuf;
    slot(s.buflen) = size;
    slot(s.curbuf) = slot(s.curbufat) = base;
    slot(s.lastbuf) = base + size;
}
void Call::memdbTick() {
    auto &s = session();
    slot(s.printfree) = 0;
    std::swap(slot(s.curbuf), slot(s.lastbuf));
    slot(s.curbufat) = word(s.curbuf);
}
void Call::memdbAlloc() {
    auto &p = slot(session().curbufat);
    result(p);
    p += arg(0);
    slot(session().dballoc) += arg(0);
}
void Call::memdbPrintFree() {
    slot(session().printfree) = 1;
}
void Call::timerRestart() {
    slot(session().numtimers) = 0;
}
void Call::timerReset() {
    timerRestart();
}
void Call::timerRelease() {
    auto &count = slot(session().numtimers);
    if (arg(0) != count - 1) {
        auto record = [&](uint32_t i) { return memory<uint8_t>(session().timers + 24 * i, 24); };
        std::memcpy(record(arg(0)), record(count - 1), 24);
    }
    --count;
}
void Call::timeMake() {
    resetCounter(*this, 16, 28);
}
void Call::timeTickRetrace() {
    if (!(++slot(session().framenum) & 127))
        resetCounter(*this, 36, 44);
}

void Call::zoomboxInit() {
    dfs_zoomboxInit(box(*this), memory<BoxRect>(arg(1)), arg(2));
}
void Call::zoomboxSet() {
    dfs_zoomboxSet(box(*this), memory<BoxRect>(arg(1)), arg(2));
}
void Call::zoomboxTick() {
    dfs_zoomboxTick(box(*this));
}
void Call::frontredReset() {
    auto &count = slot(session().numlevels);
    for (count = 0; word(session().levels + 8 * count); ++count) {
        if (count && runtime->eeCheckpointDue())
            return;
    }
}
void Call::ipIsFisheyeOn() {
    result(word(session().ipfisheye + 4 * word(word(globals.currentplayer))));
}
void Call::ipTick() {
    auto &s = session();
    for (unsigned i = 0; i < 4; ++i) {
        for (auto p : {s.ipdefocus, s.ipinvert, s.ipblur, s.ipfisheye, s.ipviewzb})
            slot(p + 4 * i) = 0;
        if (i < 3 && runtime->eeCheckpointDue())
            return;
    }
}
void Call::roomlightEnd() {
    if (!word(sys().restart))
        slot(session().roomlights) = 0;
}
void Call::roomlightGetRoomColourIntensity() {
    auto initial = word(session().roomlightinitial);
    if (initial) {
        slot(arg(1)) = word(initial + 24 * (arg(0) - 1) + 20) & 0xffffff00u;
        slot(arg(2)) = memory<RoomLight>(word(session().roomlights) + 28 * arg(0))->cur & 255;
    }
    result(initial != 0);
}
void Call::roomlightSet() {
    auto &light = *memory<RoomLight>(word(session().roomlights) + 28 * arg(0));
    light.mode = arg(1);
    light.speed = ctx->f[12];
    light.phase = ctx->f[13];
    light.col1 = arg(2);
    light.col2 = arg(3);
}
void Call::dlSetFixedRGBA() {
    slot(session().fixed_rgba) = arg(0);
}
void Call::dlPushDmaTag() {
    slot(session().pushgfxtag) = word(session().gfxtag);
    slot(session().gfxtag) = arg(0);
}
void Call::dlPopDmaTag() {
    auto tag = word(session().gfxtag);
    *memory<uint8_t>(tag + 3) = 96;
    slot(tag + 4) = 0;
    slot(session().gfxtag) = word(session().pushgfxtag);
    *memory<uint16_t>(tag) = 0;
    slot(session().pushgfxtag) = 0;
}
