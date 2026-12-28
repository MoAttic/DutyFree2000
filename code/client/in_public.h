// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "in_bindings.h"
#include "in_pointer.h"

/** The byte a stick axis reads at rest, halfway through its range. */
inline constexpr uint8_t kStickCenterByte = 128;

/** The buttons and sticks of one PS2 pad: a button mask and four axes centered at rest. The mouse
 *  is no part of the pad. It turns the view by the look. */
struct PadInput {
    uint16_t buttons = 0;
    uint8_t axes[kStickAxisCount] = {kStickCenterByte, kStickCenterByte, kStickCenterByte,
                                     kStickCenterByte};
    LookTurn look{};
};
/** Loads the scripted press list and returns its press count. Null uses the built in list. */
int pad_script(const char *list, const char *window = nullptr);
/** Drops the script, the host input, the rumble hook and every connection but player one. */
void pad_clear();
/** True while a player's pad is plugged in. */
bool pad_connected(unsigned player);
/** True while the menu owns the pad and the guest reads nothing. */
bool pad_suppressed();
/** Sends a rumble request to the host unless input is suppressed or the pad is unplugged. */
void pad_rumble(unsigned player, uint8_t small, uint8_t large);
/** The input the guest reads for a player at a frame: host input plus the script for player one. */
PadInput pad_input(uint64_t frame, unsigned player = 0);
/** The button mask of player one at a frame. */
uint16_t pad_held(uint64_t vsync);
/** Sets one button of the current host player. */
void pad_host_button(unsigned button, bool down);
/** Sets every button of the current host player from the committed input of a field: what is held
 *  and what was pressed since the last commit. */
void pad_host_commit(const MoTechTickInput &input);
/** Sets one axis of the current host player, clamped to a byte. */
void pad_host_axis(unsigned axis, int value);
/** Sets what the view of the current host player turns by in the next tick. */
void pad_host_look(LookTurn turn);
/** Clears every host player and returns to player one. */
void pad_host_clear();
/** Makes the menu own the pad so the guest reads nothing. */
void pad_host_suppress(bool suppressed);
/** Selects the host player that later button and axis calls address and sets its connection. */
void pad_host_player(unsigned player, bool connected);
/** Installs the host rumble sink. Null removes it. */
void pad_host_rumble(void (*rumble)(unsigned, uint8_t, uint8_t));
