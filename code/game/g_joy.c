// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_joy.h"
#include "g_bytes.h"
#include "g_util.h"
#include <stddef.h>
#include <string.h>

/** Layout of the guest controller record in bytes. */
enum { kJoyStrideBytes = 384, kJoyButtonOffset = 288, kJoyClearOffset = 340 };

/** Controller table: ports scanned, the state that means connected and the first remote slot. */
enum { kJoyPortCount = 8, kJoyConnectedState = 99, kJoyRemoteBase = 4, kJoyPlayerTableLevel = 102 };

/** Stick bytes: the centre byte, the upper range and the scale of the lower half. */
enum { kJoyCentreByte = 128, kJoyShockLimit = 127, kJoyAllButtons = 0xffff };

_Static_assert(sizeof(JoyController) == kJoyStrideBytes, "controller stride");
_Static_assert(offsetof(JoyController, buttons) == kJoyButtonOffset, "button offset");
_Static_assert(offsetof(JoyController, cleared) == kJoyClearOffset, "clear mask offset");

/** Counts the controller ports that report a connected pad. */
int joy_count(const JoyController *ports) {
    int count = 0;
    for (int i = 0; i < kJoyPortCount; ++i) {
        count += ports[i].state == kJoyConnectedState;
    }
    return count;
}

/** Maps a local player number to its controller slot. */
uint32_t joy_player(uint32_t player, int level, int local_count) {
    // Remote slots start at four. Level 102 uses the player table directly.
    if (level != kJoyPlayerTableLevel && (int32_t)player >= local_count) {
        return player + (unsigned)kJoyRemoteBase - (uint32_t)local_count;
    }
    return player;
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

/** Clears every button and recentres every axis. */
void joy_clear_all(JoyController *pad) {
    joy_clear(pad, kJoyAllButtons);
    for (int i = 0; i < JoyAxisCount; ++i) {
        pad->axes[i] = kJoyCentreByte;
    }
}

/** Stores the rumble strengths of both actuators, capped to the byte range. */
void joy_shock(JoyController *pad, int left, int right) {
    pad->right = (uint8_t)(right < kJoyCentreByte ? right : kJoyShockLimit);
    pad->left = (uint8_t)(left < kJoyCentreByte ? left : kJoyShockLimit);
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
