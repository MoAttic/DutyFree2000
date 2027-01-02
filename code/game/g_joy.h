// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

/** Byte widths and counts of the guest controller record and of the cheat codes. */
enum {
    JoyAreaBytes = 256,
    JoyAxisCount = 4,
    JoyMotorBytes = 4,
    JoyAlignBytes = 6,
    JoyUnknownBytes = 8,
    JoyTailBytes = 40,
    JoyCodeButtons = 20,
    JoyPortCount = 8,
    JoyMappedPorts = 4
};

/** The steps of a controller: none is plugged in, its motors are being set up, and it is read. */
enum { JoyStateAbsent = 0, JoyStateMotors = 70, JoyStateReady = 99 };

/** The guest record of one controller. Nothing uses the area of the pad library any more. */
typedef struct {
    uint8_t area[JoyAreaBytes];
    int32_t port, slot;
    int32_t type, type_before;
    int32_t state;
    int32_t id, id_before;
    uint32_t held_before;
    uint32_t buttons, pressed, released;
    int32_t axes[JoyAxisCount];
    float centre;
    uint8_t right, left, motors[JoyMotorBytes], align[JoyAlignBytes], unknown[JoyUnknownBytes];
    uint32_t cleared;
    uint8_t tail[JoyTailBytes];
} JoyController;

/** One button code of the guest and the guest function that it runs. */
typedef struct {
    uint16_t buttons[JoyCodeButtons];
    int32_t length;
    uint32_t action;
} JoyCode;

int joy_count(const JoyController *ports);
int joy_map_ports(const JoyController *ports, uint32_t *players);
uint32_t joy_entry(uint32_t player, int local_count);
uint32_t joy_player(uint32_t player, int level, int local_count);
uint32_t joy_buttons(const JoyController *pad);
void joy_clear(JoyController *pad, uint32_t mask);
void joy_clear_all(JoyController *pad);
void joy_centre(JoyController *pad);
void joy_release(JoyController *pad);
void joy_open(JoyController *pad);
void joy_shock(JoyController *pad, int left, int right);
void joy_drive_motors(JoyController *pad);
bool joy_code_entered(const JoyCode *code, const uint16_t *history, uint32_t next);
void joy_write(uint32_t *cursor, uint8_t *dst, uint32_t bits, unsigned width);
uint32_t joy_read(uint32_t *cursor, const uint8_t *src, unsigned width);
