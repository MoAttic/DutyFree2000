// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
extern "C" {
#include "g_system.h"
}
#include <algorithm>

/** Named numbers of the page routines: record offsets, camera modes, sound ids and frames. */
namespace {
constexpr int kActingSoundCount = 4;
constexpr int kAltLabelLength = 4;
constexpr int kBoundsFloatCount = 4;
constexpr int kCameraMatrixMode = 9;
constexpr int kCameraMoveMode = 3;
constexpr int kCameraPropMode = 4;
constexpr int kCameraPropModeAlt = 5;
constexpr int kConcatFrameBytes = 48;
constexpr int kCursorBytes = 12;
constexpr int kCursorStackLimit = 10;
constexpr int kDefaultCursorType = 16;
constexpr int kDisplayEntryBytes = 8;
constexpr float kFixedPointOne = 65536.0f;
constexpr int kFrontEndLevel = 102;
constexpr int kFrontMouseOffset = 32;
constexpr int kFrontPageBoxesOffset = 8;
constexpr int kFrontPageCountOffset = 12;
constexpr int kFrontPageSelectOffset = 28;
constexpr int kFrontPageValueOffset = 24;
constexpr int kGvFormatNamelessOffset = 8;
constexpr int kGvFormatValueOffset = 16;
constexpr int kHalfWordBits = 16;
constexpr int kLanguageKeyLimit = 1246;
constexpr int kMatrixLabelAltOffset = 8;
constexpr int kMatrixLabelLength = 7;
constexpr int kMtreeBoxIdOffset = 8;
constexpr int kMtreeEntryBytes = 8;
constexpr int kMusicVolumeScale = 0x3fff;
constexpr int kMusicVolumeShiftBits = 4;
constexpr int kPlayerPropViewOffset = 904;
constexpr int kPlayerSavedViewOffset = 384;
constexpr int kPropLabelLength = 9;
constexpr int kSecondArgRegister = 5;
constexpr int kSoundBack = 142;
constexpr int kSoundForward = 143;
constexpr int kSoundOff = 151;
constexpr int kSoundOn = 150;
constexpr int kSoundStopFrameBytes = 32;
constexpr int kStreamVolumeFade = 176;
constexpr int kStreamVolumeImmediate = 192;
constexpr int kThirdArgRegister = 6;
constexpr int kVafmtFrameBytes = 48;
constexpr int kZoomDestCount = 3;
} // namespace

namespace {
/** Returns the guest address of the current menu tree entry. */
uint32_t treeEntry(Call &c) {
    return c.sys().mtree + kMtreeEntryBytes * c.word(c.sys().mtreepos);
}
/** Saves the cursor of the current page and restores the one of the page it moves to. */
void changeCursor(Call &c, int delta) {
    auto &pos = c.slot(c.sys().cursorstackpos);
    const bool past_end = delta > 0 && int32_t(pos) >= kCursorStackLimit;
    const bool past_start = delta < 0 && int32_t(pos) <= 0;
    if (past_end || past_start) {
        return;
    }
    auto mouse = c.memory<int32_t>(c.word(c.globals.front) + kFrontMouseOffset, 2);
    auto &type = *c.memory<int32_t>(c.sys().mmcursor);
    *c.memory<Cursor>(c.sys().cursorstack + kCursorBytes * pos) = {type, mouse[0], mouse[1]};
    pos += static_cast<uint32_t>(delta);
    if (pos < kCursorStackLimit) {
        auto saved = c.memory<Cursor>(c.sys().cursorstack + kCursorBytes * pos);
        type = saved->type;
        mouse[0] = saved->x;
        mouse[1] = saved->y;
    }
}
/** Sends a music volume change to the stream service, immediately or faded. */
void volume(Call &c, uint32_t vol, bool immediate) {
    c.guestCall(c.sys().stream_RPC, immediate ? kStreamVolumeImmediate : kStreamVolumeFade,
                (vol << kHalfWordBits) | vol);
}
} // namespace
/** Returns the text of a game variable, formatting numbers through the guest formatter. */
void Call::gvGetStringValue() {
    auto &v = *memory<GameVariable>(arg(0));
    if (v.display) {
        for (auto p = v.display; word(p + kWordBytes); p += kDisplayEntryBytes) {
            if (int32_t(word(p)) != v.value) {
                continue;
            }
            auto key = word(p + kWordBytes);
            return result(!sys().earlyUS && int32_t(key) < kLanguageKeyLimit ? languageText(key)
                                                                             : key);
        }
    }
    auto format = sys().gvFormat + (v.name ? 0 : kGvFormatNamelessOffset);
    if (!(v.flags & 2)) {
        return result(nestedCall(globals.vafmt, kVafmtFrameBytes,
                                 {format + kGvFormatValueOffset, uint32_t(v.value), v.name}));
    }
    // The EE passes the promoted double in one 64-bit argument register.
    auto nested = *ctx;
    nested.pc = globals.vafmt;
    nested.r[kStackPointerRegister] = _mm_cvtsi32_si128(
        static_cast<int32_t>(getRegU32(ctx, kStackPointerRegister) - kVafmtFrameBytes));
    nested.r[kFirstArgRegister] = _mm_cvtsi32_si128(static_cast<int32_t>(format));
    nested.r[kSecondArgRegister] =
        _mm_cvtsi64_si128(std::bit_cast<int64_t>(double(float(v.value) / kFixedPointOne)));
    nested.r[kThirdArgRegister] = _mm_cvtsi32_si128(static_cast<int32_t>(v.name));
    runtime->dispatchGuestBranch(ram, &nested,
                                 {nested.pc, ctx->pc, getRegU32(ctx, kReturnAddressRegister),
                                  PS2Runtime::GuestBranchKind::DirectCall, "vafmt"});
    result(getRegU32(&nested, 2));
}
/** Sets a game variable and runs its change handler. */
void Call::gvSetValue() {
    auto v = memory<GameVariable>(arg(0));
    auto old = v->value;
    dfs_setVariable(v, sarg(1));
    if (v->change) {
        guestCall(v->change, arg(0), static_cast<uint32_t>(old));
    }
}
/** Computes the bounds of every box of a front end page. */
void Call::frontGetPageSize() {
    const int count = sword(arg(0) + kFrontPageCountOffset);
    dfs_bounds(count > 0 ? memory<PageBox>(word(arg(0) + kFrontPageBoxesOffset),
                                           static_cast<uint32_t>(count))
                         : nullptr,
               count, memory<int>(arg(1), kBoundsFloatCount));
}
/** Finds the box with a given id on a front end page. */
void Call::frontGetBox() {
    auto p = word(arg(0) + kFrontPageBoxesOffset);
    const uint32_t n = word(arg(0) + kFrontPageCountOffset);
    for (uint32_t i = 0; i < n; i++, p += sizeof(PageBox)) {
        if (memory<PageBox>(p)->id == uint16_t(arg(1))) {
            return result(p);
        }
    }
    result(0);
}
/** Selects the page and value of the front end. */
void Call::frontPageSet() {
    auto front = word(globals.front);
    slot(front + kFrontPageValueOffset) = arg(1);
    slot(front + kFrontPageSelectOffset) = arg(0);
}
/** Fills the menu tree state bytes with one value. */
void Call::setStates() {
    std::memset(memory<uint8_t>(sys().mtreepos - kWordBytes, kWordBytes), sarg(0), kWordBytes);
}
/** Moves the menu tree back to its root. */
void Call::pageRoot() {
    slot(sys().mtreepos) = 0;
}
/** Leaves the current menu page and plays the back sound. */
void Call::pageOut() {
    for (unsigned i = 0; i < kActingSoundCount; i++) {
        nestedCall(sys().actingsoundStop, kSoundStopFrameBytes, {i});
    }
    auto &pos = slot(sys().mtreepos);
    if (int32_t(--pos) >= 0) {
        auto front = word(globals.front);
        slot(front + kFrontPageValueOffset) = word(treeEntry(*this) + kWordBytes);
        slot(front + kFrontPageSelectOffset) = 0;
    } else {
        pos = UINT32_MAX;
    }
    guestCall(sys().soundStart, kSoundBack);
}
/** Enters a menu page and plays the forward sound. */
void Call::pageIn() {
    ++slot(sys().mtreepos);
    slot(treeEntry(*this)) = 0;
    *memory<uint16_t>(word(arg(0)) + kMtreeBoxIdOffset) = *memory<uint16_t>(arg(0) + kWordBytes);
    guestCall(sys().soundStart, kSoundForward);
}
/** Rebuilds the menu tree title text from the current entry. */
void Call::makemtreeTitle() {
    auto title = word(treeEntry(*this));
    *memory<uint8_t>(sys().mtreetitle) = 0;
    if (title) {
        nestedCall(globals.concat, kConcatFrameBytes, {sys().mtreetitle, title});
    }
}
/** Sets the title of the current menu tree entry. */
void Call::pageSetTitle() {
    slot(treeEntry(*this)) = arg(0);
    makemtreeTitle();
}
/** Sets the page of the current menu tree entry and its title. */
void Call::pageSet() {
    slot(treeEntry(*this) + kWordBytes) = arg(1);
    pageSetTitle();
}

/** Resets the cursor stack to the centre of the screen. */
void Call::mmResetCursorPos() {
    auto mouse = memory<int32_t>(word(globals.front) + kFrontMouseOffset, 2);
    for (uint32_t i = 0; i < 2; i++) {
        mouse[i] = int32_t(word(sys().w_w + i * kWordBytes) << kHalfWordBits) >> 1;
    }
    std::fill_n(memory<Cursor>(sys().cursorstack, kCursorStackLimit), kCursorStackLimit,
                Cursor{kDefaultCursorType, mouse[0], mouse[1]});
}
/** Saves the cursor and moves one level up the cursor stack. */
void Call::mmPushCursorPos() {
    changeCursor(*this, 1);
}
/** Moves one level down the cursor stack and restores the cursor. */
void Call::mmPopCursorPos() {
    changeCursor(*this, -1);
}
/** Starts a tile zoom window and applies the screen height. */
void Call::zoomtileWindow() {
    auto z = memory<Zoom>(sys().zoomtilewcx);
    *z = {int(arg(0)), int(arg(1)), int(arg(2)), 0, 0};
    dfs_zoom(z, static_cast<int>(sys().screenHeight));
}
/** Stores the destination of the tile zoom window. */
void Call::zoomtileWindowDest() {
    slot(globals.zoomdestframes) = arg(kArg3);
    for (int i = 0; i < kZoomDestCount; i++) {
        slot(sys().zoomtiledest + kWordBytes * static_cast<uint32_t>(i)) = arg(i);
    }
}
/** Advances the tile zoom window by one frame. */
void Call::zoomtileWindowTick() {
    dfs_zoomTick(memory<Zoom>(sys().zoomtilewcx),
                 memory<int32_t>(sys().zoomtiledest, kZoomDestCount),
                 static_cast<int>(sys().screenHeight));
}
/** Returns the distance that matches the size of a tile. */
void Call::zoomtileSizeToDist() {
    auto tile = memory<int32_t>(word(sys().tiles + kWordBytes * arg(0)), 2);
    ctx->f[0] = dfs_tileDistance(tile[0], tile[1]);
}

/** Stores the debug menu joystick mode. */
void Call::debugmenuSetJoyMode() {
    slot(sys().debugmenujoymode) = arg(0);
}
/** Returns the debug menu joystick mode. */
void Call::debugmenuGetJoyMode() {
    result(word(sys().debugmenujoymode));
}
/** Switches the camera to the move view. */
void Call::startmoveview() {
    slot(globals.camera) = kCameraMoveMode;
}
/** Switches the camera to the game view. */
void Call::startgameview() {
    slot(globals.camera) = 0;
}
/** Switches the camera to the third person view. */
void Call::startthirdpersonview() {
    slot(globals.camera) = 1;
}
/** Cycles the prop view of the current player. */
void Call::cyclepropview() {
    auto player = word(globals.currentplayer);
    slot(player + kPlayerPropViewOffset) = word(player + kPlayerSavedViewOffset);
    auto &mode = slot(globals.camera);
    mode =
        mode == kCameraPropMode || mode == kCameraPropModeAlt ? kCameraMatrixMode : kCameraPropMode;
}
/** Returns the menu text that names the current prop view. */
void Call::getpropview() {
    if (!word(word(globals.currentplayer) + kPlayerPropViewOffset)) {
        return menuText(false);
    }
    auto mode = word(globals.camera);
    bool prop = mode == kCameraPropMode || mode == kCameraPropModeAlt;
    const uint32_t matrix_offset = mode == kCameraMatrixMode ? 0 : kMatrixLabelAltOffset;
    auto label = prop ? sys().propLabel : sys().matrixLabel + matrix_offset;
    const uint32_t matrix_length = mode == kCameraMatrixMode ? kMatrixLabelLength : kAltLabelLength;
    unsigned n = prop ? kPropLabelLength : matrix_length;
    std::memcpy(memory<char>(sys().propText, n), memory<char>(label, n), n);
    result(sys().propText);
}
/** Flips the invincible setting and plays its sound. */
void Call::toggleinvincible() {
    auto &flag = slot(globals.invincible);
    flag = 1 - flag;
    guestCall(sys().soundStart, flag ? kSoundOn : kSoundOff);
}
/** Stands in for a menu action the game never finished. */
void Call::notdone() {}
/** Returns the state of the music player. */
void Call::musicGetState() {
    result(word(sys().musicstate));
}
/** Sets the music volume. */
void Call::musicSetVol() {
    volume(*this, arg(0), arg(1));
}
/** Sets the music volume used on the front end. */
void Call::musicSetFrontEndVolume() {
    int vol = word(sys().gv_playmusic)
                  ? int32_t(word(sys().gv_musicvolume) * kMusicVolumeScale) >> kMusicVolumeShiftBits
                  : 0;
    if (word(globals.level) == kFrontEndLevel) {
        vol >>= 1;
    }
    volume(*this, static_cast<uint32_t>(vol), false);
}
