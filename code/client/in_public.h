// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "in_bindings.h"
#include "in_pointer.h"

struct PadInput {
    uint16_t buttons = 0;
    uint8_t axes[4] = {128, 128, 128, 128};
};
int pad_script(const char *list, const char *window = nullptr);
void pad_clear();
bool pad_connected(unsigned player);
bool pad_suppressed();
void pad_rumble(unsigned player, uint8_t small, uint8_t large);
PadInput pad_input(uint64_t frame, unsigned player = 0);
uint16_t pad_held(uint64_t vsync);
void pad_host_button(unsigned button, bool down);
void pad_host_axis(unsigned axis, int value);
void pad_host_clear();
void pad_host_suppress(bool suppressed);
void pad_host_player(unsigned player, bool connected);
void pad_host_rumble(void (*rumble)(unsigned, uint8_t, uint8_t));
