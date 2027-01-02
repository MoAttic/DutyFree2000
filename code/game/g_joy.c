// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_joy.h"
#include "g_bytes.h"
#include "g_util.h"
#include <stddef.h>
#include <string.h>

/** Layout of the guest controller record in bytes. */
enum {
    kJoyStrideBytes = 384,
    kJoyPortOffset = 256,
    kJoyStateOffset = 272,
    kJoyButtonOffset = 288,
    kJoyAlignOffset = 326,
    kJoyClearOffset = 340,
    kJoyCodeBytes = 48
};

/** The first entry of a remote player, and the level that uses the player table directly. */
enum { kJoyRemoteBase = 4, kJoyPlayerTableLevel = 102 };

/** The centre byte of a stick, the strongest rumble and the bit that the game flips in it. */
enum { kJoyCentreByte = 128, kJoyShockLimit = 127, kJoyMotorFlip = 128, kJoyAllButtons = 0xffff };

/** The part of a stick around its centre that reads as rest, after a controller was opened. */
static const float kJoyOpenCentre = 0.25f;

_Static_assert(sizeof(JoyController) == kJoyStrideBytes, "controller stride");
_Static_assert(offsetof(JoyController, port) == kJoyPortOffset, "port offset");
_Static_assert(offsetof(JoyController, state) == kJoyStateOffset, "state offset");
_Static_assert(offsetof(JoyController, buttons) == kJoyButtonOffset, "button offset");
_Static_assert(offsetof(JoyController, align) == kJoyAlignOffset, "motor order offset");
_Static_assert(offsetof(JoyController, cleared) == kJoyClearOffset, "clear mask offset");
_Static_assert(sizeof(JoyCode) == kJoyCodeBytes, "button code stride");

/** Counts the controller ports that report a connected pad. */
int joy_count(const JoyController *ports) {
    int count = 0;
    for (int i = 0; i < JoyPortCount; ++i) {
        count += ports[i].state == JoyStateReady;
    }
    return count;
}

/** Gives the first ready controllers to the local players and returns how many are ready. The entry
 *  of a player without one stays. */
int joy_map_ports(const JoyController *ports, uint32_t *players) {
    int count = 0;
    for (int i = 0; i < JoyPortCount; ++i) {
        if (ports[i].state != JoyStateReady) {
            continue;
        }
        if (count < JoyMappedPorts) {
            players[count] = (uint32_t)i;
        }
        ++count;
    }
    return count;
}

/** Maps a player number to its entry in the player table. Remote entries start at four. */
uint32_t joy_entry(uint32_t player, int local_count) {
    if ((int32_t)player >= local_count) {
        return player + (unsigned)kJoyRemoteBase - (uint32_t)local_count;
    }
    return player;
}

/** Maps a player number to its entry in a level. Level 102 uses the player table directly. */
uint32_t joy_player(uint32_t player, int level, int local_count) {
    return level == kJoyPlayerTableLevel ? player : joy_entry(player, local_count);
}

/** Gives the held buttons without the ones the game cleared. */
uint32_t joy_buttons(const JoyController *pad) {
    return pad->buttons & ~pad->cleared;
}

/** Marks buttons as cleared and drops them from the pressed set. */
void joy_clear(JoyController *pad, uint32_t mask) {
    pad->cleared |= mask;
    pad->pressed &= ~mask;
}

/** Recentres every axis. */
void joy_centre(JoyController *pad) {
    for (int i = 0; i < JoyAxisCount; ++i) {
        pad->axes[i] = kJoyCentreByte;
    }
}

/** Clears every button and recentres every axis. */
void joy_clear_all(JoyController *pad) {
    joy_clear(pad, kJoyAllButtons);
    joy_centre(pad);
}

/** Lets go of every button and stick. */
void joy_release(JoyController *pad) {
    pad->buttons = 0;
    pad->pressed = 0;
    pad->released = 0;
    joy_centre(pad);
}

/** Stops the motors of a controller and gives its sticks their first dead zone. */
void joy_open(JoyController *pad) {
    pad->right = 0;
    pad->left = 0;
    bytes_zero(pad->motors, sizeof pad->motors);
    pad->centre = kJoyOpenCentre;
}

/** Stores the rumble strengths of both actuators, capped to the byte range. */
void joy_shock(JoyController *pad, int left, int right) {
    pad->right = (uint8_t)(right < kJoyCentreByte ? right : kJoyShockLimit);
    pad->left = (uint8_t)(left < kJoyCentreByte ? left : kJoyShockLimit);
}

/** Flips the top bit of each motor that runs. The game adds 128 to it in every tick, so the
 *  strength that it stored alternates. */
void joy_drive_motors(JoyController *pad) {
    if (pad->right) {
        pad->right = (uint8_t)(pad->right + kJoyMotorFlip);
    }
    if (pad->left) {
        pad->left = (uint8_t)(pad->left + kJoyMotorFlip);
    }
}

/** Tells whether the newest presses are a button code. The history is a ring, and next is the place
 *  of the press to come. */
bool joy_code_entered(const JoyCode *code, const uint16_t *history, uint32_t next) {
    const uint32_t length = (uint32_t)code->length;
    for (uint32_t i = 0; i < length; ++i) {
        const uint32_t at = (next + JoyCodeButtons - length + i) % JoyCodeButtons;
        if (history[at] != code->buttons[i]) {
            return false;
        }
    }
    return true;
}

/** Writes the low bytes of a value into a replay payload. Float bit patterns stay intact. */
void joy_write(uint32_t *cursor, uint8_t *dst, uint32_t bits, unsigned width) {
    // Replay payloads can start at any byte.
    bytes_copy(dst, &bits, width);
    *cursor += width;
}

/** Reads the low bytes of a value from a replay payload. */
uint32_t joy_read(uint32_t *cursor, const uint8_t *src, unsigned width) {
    uint32_t bits = 0;
    bytes_copy(&bits, src, width);
    *cursor += width;
    return bits;
}
