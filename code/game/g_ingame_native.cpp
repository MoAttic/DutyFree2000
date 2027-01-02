// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_ingame_native.h"
extern "C" {
#include "g_environment.h"
}

namespace {
/** Record offsets, sizes and limits of menu/ingame.c. */
constexpr int kControlsWeaponChangeOffset = 88;
constexpr int kOptionMaskAutoAim = 128;
constexpr int kOptionMaskCrouch = 4;
constexpr int kOptionMaskLookAhead = 8;
constexpr int kOptionMaskVibration = 16;
constexpr int kPlayerControlsOffset = 24;

/** Returns the control settings address of the current player. */
uint32_t controls(GuestCall &c) {
    return c.word(c.word(c.globals.currentplayer) + kPlayerControlsOffset);
}

/** Sets or clears one control option bit from the value the call names. */
void option(GuestCall &c, uint16_t mask, bool inverted = false) {
    dfs_controlFlag(c.memory<uint16_t>(controls(c) + 2), mask, (c.word(c.arg(0)) != 0) != inverted);
}
} // namespace

/** Applies the aim mode option to the controls. */
void IngameUnit::aimmode_onchange() {
    option(*this, 2, true);
}

/** Applies the crouch mode option to the controls. */
void IngameUnit::crouchmode_onchange() {
    option(*this, kOptionMaskCrouch, true);
}

/** Applies the look ahead option to the controls. */
void IngameUnit::lookahead_onchange() {
    option(*this, kOptionMaskLookAhead);
}

/** Applies the inverted look option to the controls. */
void IngameUnit::invlook_onchange() {
    option(*this, 1);
}

/** Applies the auto aim option to the controls. */
void IngameUnit::autoaim_onchange() {
    option(*this, kOptionMaskAutoAim);
}

/** Applies the vibration option to the controls. */
void IngameUnit::vibration_onchange() {
    option(*this, kOptionMaskVibration);
}

/** Applies the weapon change option to the controls. */
void IngameUnit::wpchange_onchange() {
    slot(controls(*this) + kControlsWeaponChangeOffset) = word(arg(0));
}
