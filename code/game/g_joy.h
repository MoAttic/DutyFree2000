// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Guest record stride and fields used by the controller queries.
typedef struct {
    uint8_t pad[272];
    int32_t state;
    uint8_t reserved[12];
    uint32_t buttons, pressed, released;
    int32_t axes[4];
    float centre;
    uint8_t right, left, actuator[18];
    uint32_t cleared;
    uint8_t tail[40];
} JoyController;

int joy_count(const JoyController *ports);
uint32_t joy_player(uint32_t player, int level, int local_count);
float joy_fix(int value, float centre);
float joy_axis(const JoyController *pad, unsigned axis);
uint32_t joy_buttons(const JoyController *pad);
void joy_clear(JoyController *pad, uint32_t mask);
void joy_clear_all(JoyController *pad);
void joy_shock(JoyController *pad, int left, int right);
void joy_write(uint32_t *cursor, uint8_t *dst, uint32_t bits, unsigned width);
uint32_t joy_read(uint32_t *cursor, const uint8_t *src, unsigned width);

#ifdef __cplusplus
}
#endif
