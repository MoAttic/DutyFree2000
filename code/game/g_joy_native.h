// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_joy.h"
}

/** The native functions of joy/joy.c. */
struct JoyUnit : GuestCall {
    void joyMake();
    void controllerOpen();
    void joyTick();
    void joyMtapTick();
    void controllerTick();
    void cheatTick();
    void joyNum();
    void joyUpdatePorts();
    void joyMtapGetSlots();
    void joyFixVal();
    void joyBut();
    void joyNewBut();
    void joyReleaseBut();
    void joyClearButs();
    void joyClearAll();
    void joySetCentreZone();
    void joyGetAxis();
    void joySetShock();
    void joyGetShockLeft();
    void joyGetShockRight();
    void joyNewButLOCAL();
    void joyButLOCAL();
    void joyGetAxisLOCAL();
    void setCheat();
    void cheat1();
    void setcheat1();
    void setcheat2();
    void setcheat3();
    void setcheat4();
    void setcheat5();
    void BuffAddu8();
    void BuffAddu16();
    void BuffAddu32();
    void BuffAddfloat();
    void BuffRemoveu8();
    void BuffRemoveu16();
    void BuffRemoveu32();
    void BuffRemovefloat();
    void putControllerInBuff();
    void getControllerFromBuff();
    void getControllerNumber();
    /** Starts the playback of a demo with the seed of every demo, or ends it. The host records from
     *  here on when it was asked for. */
    void replayReset();
    /** Plays the records of a tick, and the view turns by their look word. */
    void replayTick();

    /** Writes a value into a buffer and moves its cursor on. */
    void bufferAdd(uint32_t &cursor, uint32_t bits, unsigned width);
    /** Reads a value from a buffer and moves its cursor on. */
    uint32_t bufferRemove(uint32_t &cursor, unsigned width);
    /** The controller of the player that the call names. */
    JoyController *controller(bool local = false) const;
    /** The number of the controller behind the player that a packet of the link names. */
    uint32_t linkController() const;
    /** The controllers that the game polls. */
    JoyController *ports() const;
    /** Steps the setup of a controller and reads its pad. */
    void tickController(JoyController &pad);
    /** Notes the buttons of a controller for the button codes. */
    void notePress(uint32_t buttons);
    /** Flips a flag of the table and plays the sound of its new state. */
    void flipFlag(uint32_t number);
    /** Plays the sound of a flag that went on or off. */
    void soundFlag(bool on);
    /** Plays the record of one player. False when the random numbers left the recording. */
    bool playRecord(JoyController &pad);
};

/** The record of the controller that drives a player. The number of a local player counts the
 *  players of this machine alone. */
JoyController *player_controller(const GuestCall &call, uint32_t player, bool local);
