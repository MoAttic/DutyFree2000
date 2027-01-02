// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_joy.h"
}

/** The native functions of joy/joy.c. */
struct JoyUnit : GuestCall {
    void joyNum();
    void joyBut();
    void joyNewBut();
    void joyReleaseBut();
    void joyClearButs();
    void joyClearAll();
    void joySetCentreZone();
    void joySetShock();
    void joyGetShockLeft();
    void joyGetShockRight();
    void joyNewButLOCAL();
    void joyButLOCAL();
    void BuffAddu8();
    void BuffAddu16();
    void BuffAddu32();
    void BuffAddfloat();
    void BuffRemoveu8();
    void BuffRemoveu16();
    void BuffRemoveu32();
    void BuffRemovefloat();
    /** Writes a value into a buffer and moves its cursor on. */
    void bufferAdd(uint32_t bits, unsigned width);
    /** Reads a value from a buffer and moves its cursor on. */
    uint32_t bufferRemove(unsigned width);
    /** The controller of the player that the call names. */
    JoyController *controller(bool local = false) const;
    /** Starts the playback of a demo with the seed of every demo, or ends it. The host records from
     *  here on when it was asked for. */
    void replayReset();
    /** The guest plays the record of a tick, and the view turns by its look word. */
    void replayTick();
    /** Polls the controllers as the game does, then records what the tick read. */
    void joyTick();
};

/** The record of the controller that drives a player. The number of a local player counts the
 *  players of this machine alone. */
JoyController *player_controller(const GuestCall &call, uint32_t player, bool local);
