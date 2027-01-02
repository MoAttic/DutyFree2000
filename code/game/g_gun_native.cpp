// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_gun_native.h"
extern "C" {
#include "g_session.h"
}
#include "g_guest_loop.h"

namespace {
/** Record offsets, sizes and limits of gun/gun.c. */
constexpr int kActorBodyOffset = 352;
constexpr int kActorGunOffset = 260;
constexpr int kActorInfoOffset = 64;
constexpr int kActorMineSlotsOffset = 4544;
constexpr int kActorMovingOffset = 484;
constexpr int kBodyGunSlotsOffset = 268;
constexpr int kFlashFlagsOffset = 292;
constexpr int kGunInfoOffset = 64;
constexpr int kGunSlotBytes = 108;
constexpr int kHandFrameBytes = 48;
constexpr int kInfoFlagsPointerOffset = 32;
constexpr int kMineGun = 19;
constexpr int kMineSlotCount = 20;
constexpr uint32_t kMuzzleFlashClearMask = 3u;
constexpr int kNestedFrameBytes = 32;
constexpr int kNoAutoAimGunA = 6;
constexpr int kNoAutoAimGunB = 17;
constexpr int kRightHandBlockedFlag = 0x800;
constexpr int kAmmoCountsOffset = 620;
constexpr int kAmmoGunLimit = 30;
constexpr int kAmmoInfoBytes = 8;
constexpr int kComboFieldCount = 4;
constexpr int kGunAmmoTypeOffset = 16;
constexpr int kGunRecordBytes = 400;

/** Returns a reference to the muzzle flash flags of a gun info record. */
uint16_t &flashFlags(GuestCall &c, uint32_t info) {
    return *c.memory<uint16_t>(c.word(info + kInfoFlagsPointerOffset) + kFlashFlagsOffset);
}

/** Tells whether a hand of an actor can hold a gun. */
bool handAble(GuestCall &c, bool right) {
    if (!c.word(c.arg(0) + kActorMovingOffset)) {
        return true;
    }
    return right &&
           !(c.word(c.globals.game_params + kGameParamsFlagsOffset) & kRightHandBlockedFlag);
}

/** Tells whether a hand of an actor currently holds a usable gun. */
bool handActive(GunUnit &c, bool right) {
    auto target = right ? c.globals.gunRightHandAble : c.globals.gunLeftHandAble;
    return c.nestedCall(target, kNestedFrameBytes, {c.arg(0)}) &&
           c.comboField(c.word(c.arg(0) + kActorGunOffset), right ? 2 : 1) != -1;
}
} // namespace

/** Turns on the muzzle flash of a character. */
void GunUnit::chrMuzzleFlash() {
    flashFlags(*this, word(arg(0) + kActorInfoOffset)) |= 1;
}

/** Turns off the muzzle flash of a character gun. */
void GunUnit::gunChrMuzzleOff() {
    auto chr = word(arg(0) + kActorBodyOffset);
    auto info = word(chr + kBodyGunSlotsOffset + (arg(1) ? 0 : kGunSlotBytes) + kGunInfoOffset);
    if (info) {
        flashFlags(*this, info) &= static_cast<uint16_t>(~kMuzzleFlashClearMask);
    }
}

/** Tells whether a gun stays selected with no ammunition left. */
void GunUnit::gunShouldKeepWithNoAmmo() {
    result(arg(1) == kMineGun &&
           dfs_hasMines(guest_loop(*this),
                        memory<uint32_t>(arg(0) + kActorMineSlotsOffset, kMineSlotCount)));
}

/** Tells whether the actor still has mines to detonate. */
void GunUnit::gunCanDetonateMines() {
    result(dfs_hasMines(guest_loop(*this),
                        memory<uint32_t>(arg(0) + kActorMineSlotsOffset, kMineSlotCount)));
}

/** Tells whether the left hand can hold a gun. */
void GunUnit::gunLeftHandAble() {
    result(handAble(*this, false));
}

/** Tells whether the right hand can hold a gun. */
void GunUnit::gunRightHandAble() {
    result(handAble(*this, true));
}

/** Tells whether the left hand holds a usable gun. */
void GunUnit::gunLeftHandActive() {
    result(handActive(*this, false));
}

/** Tells whether the right hand holds a usable gun. */
void GunUnit::gunRightHandActive() {
    result(handActive(*this, true));
}

/** Tells whether both hands hold usable guns. */
void GunUnit::gunBothHandsActive() {
    auto left = nestedCall(globals.gunLeftHandActive, kHandFrameBytes, {arg(0)});
    auto right = nestedCall(globals.gunRightHandActive, kHandFrameBytes, {arg(0)});
    result(left && right);
}

/** Tells whether the gun type of an actor uses auto aim. */
void GunUnit::gunDoesAutoAim() {
    auto type = arg(0) ? word(arg(0) + kActorGunOffset) : 0;
    result(type != kNoAutoAimGunA && type != kNoAutoAimGunB);
}

/** Reads one field of a gun combo, whose width depends on the game version. */
int32_t GunUnit::comboField(uint32_t combo, unsigned field) const {
    auto address = globals.guncombos + (kComboFieldCount * combo + field) * globals.comboFieldBytes;
    return globals.comboFieldBytes == 2 ? *memory<int16_t>(address) : *memory<int32_t>(address);
}

/** Fills the ammunition of both hand guns of a combo to its maximum. */
void GunUnit::gunSetAmmoToMax() {
    for (unsigned hand : {1u, 2u}) {
        const auto gun = static_cast<uint32_t>(comboField(arg(1), hand));
        if (gun < kAmmoGunLimit) {
            auto type = word(globals.guns + kGunRecordBytes * gun + kGunAmmoTypeOffset);
            *memory<uint32_t>(arg(0) + kAmmoCountsOffset + kWordBytes * type) =
                word(globals.ammoinfo + kAmmoInfoBytes * type);
        }
    }
}
