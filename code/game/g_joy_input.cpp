// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_joy_input.h"
#include <stdexcept>
#include <string>
#include <utility>

namespace {
/** A controller number holds the port above these bits and the multitap slot in them. */
constexpr uint32_t kSlotBits = 2;
constexpr uint32_t kSlotMask = (1u << kSlotBits) - 1;
/** The ports of the console and the pads that a multitap takes. */
constexpr uint32_t kPorts = 2, kMultitapSlots = 4;
/** The players that only a multitap on the first port can hold. */
constexpr unsigned kThirdPlayer = 2, kFourthPlayer = 3;
/** The fields a turn of the view waits for a player tick. A late frame of the guest spans a few. */
constexpr uint32_t kMostWaitingFields = 8;

GameRumble g_rumble;

/** Adds two angles, which wrap at a full turn. */
int32_t add_angles(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b));
}

/** Tells whether the first port holds a multitap, which the third player brings. */
bool multitap() {
    return g_pad_seats[kThirdPlayer].pad.connected || g_pad_seats[kFourthPlayer].pad.connected;
}
} // namespace

void game_feed_pad(unsigned player, const GamePad &pad) {
    if (player >= kGuestPlayers) {
        throw std::out_of_range("The guest has no player " + std::to_string(player));
    }
    GamePadSeat &seat = g_pad_seats[player];
    seat.pad = pad;
    if (++seat.fields > kMostWaitingFields) {
        seat.waiting = {};
        seat.fields = kMostWaitingFields;
    }
    seat.waiting = {add_angles(seat.waiting.yaw, pad.look.yaw),
                    add_angles(seat.waiting.pitch, pad.look.pitch)};
}

unsigned game_pad_player(uint32_t controller) {
    const uint32_t port = controller >> kSlotBits, slot = controller & kSlotMask;
    if (port >= kPorts) {
        return kGuestPlayers;
    }
    if (multitap()) {
        return port == 0 ? slot : kGuestPlayers;
    }
    return slot == 0 ? port : kGuestPlayers;
}

uint32_t game_pad_slots(uint32_t port) {
    return port == 0 && multitap() ? kMultitapSlots : 1;
}

GameLookTurn game_take_look(uint32_t controller) {
    const unsigned player = game_pad_player(controller);
    if (player >= kGuestPlayers) {
        return {};
    }
    g_pad_seats[player].fields = 0;
    return std::exchange(g_pad_seats[player].waiting, {});
}

void game_drop_looks() {
    for (GamePadSeat &seat : g_pad_seats) {
        seat.waiting = {};
    }
}

void game_set_rumble(GameRumble rumble) {
    g_rumble = rumble;
}

void game_rumble(unsigned player, uint8_t small, uint8_t large) {
    if (g_rumble) {
        g_rumble(player, small, large);
    }
}
