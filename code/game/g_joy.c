// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_joy.h"
#include "g_util.h"
#include <stddef.h>
#include <string.h>

_Static_assert(sizeof(JoyController) == 384, "controller stride");
_Static_assert(offsetof(JoyController, buttons) == 288, "button offset");
_Static_assert(offsetof(JoyController, cleared) == 340, "clear mask offset");

int joy_count(const JoyController *ports) {
    int count = 0;
    for (int i = 0; i < 8; ++i)
        count += ports[i].state == 99;
    return count;
}

uint32_t joy_player(uint32_t player, int level, int local_count) {
    // Remote slots start at four. Level 102 uses the player table directly.
    if (level != 102 && (int32_t)player >= local_count)
        return player + 4u - (uint32_t)local_count;
    return player;
}

float joy_fix(int value, float centre) {
    float delta = (int32_t)((uint32_t)value - 128u);
    float f = value < 128 ? delta * 0.0078125f : delta / 127.0f;
    if (centre > 0.0f) {
        if (f < -centre)
            return util_ratio(f + centre, 1.0f - centre);
        if (f > centre)
            return util_ratio(f - centre, 1.0f - centre);
        return 0.0f;
    }
    return f;
}

float joy_axis(const JoyController *pad, unsigned axis) {
    static const unsigned channel[] = {0, 2, 1, 3};
    if (axis >= 4)
        return 0.0f;
    float f = joy_fix(pad->axes[channel[axis]], pad->centre);
    return axis & 1 ? -f : f;
}

uint32_t joy_buttons(const JoyController *pad) {
    return pad->buttons & ~pad->cleared;
}

void joy_clear(JoyController *pad, uint32_t mask) {
    pad->cleared |= mask;
    pad->pressed &= ~mask;
}

void joy_clear_all(JoyController *pad) {
    joy_clear(pad, 0xffff);
    for (int i = 0; i < 4; ++i)
        pad->axes[i] = 128;
}

void joy_shock(JoyController *pad, int left, int right) {
    pad->right = right < 128 ? right : 127;
    pad->left = left < 128 ? left : 127;
}

// Replay payloads can start at any byte. Preserve float bit patterns.
void joy_write(uint32_t *cursor, uint8_t *dst, uint32_t bits, unsigned width) {
    memcpy(dst, &bits, width);
    *cursor += width;
}

uint32_t joy_read(uint32_t *cursor, const uint8_t *src, unsigned width) {
    uint32_t bits = 0;
    memcpy(&bits, src, width);
    *cursor += width;
    return bits;
}
