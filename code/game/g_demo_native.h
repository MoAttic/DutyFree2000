// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
#include "g_public.h"
#include <string>

/** The modes of replayReset: nothing plays, and a demo plays. */
constexpr uint32_t kReplayOff = 0, kReplayPlay = 1;

/** The native functions of game/demo.c. */
struct DemoUnit : GuestCall {
    void demoGetHeader();
    void demoEnd();
    /** Loads a demo by its number. It stands on the guest only while the host brings demos. */
    void demoLoad();
    /** Copies a demo of the host into guest memory and arms playback of it. */
    void playHostFile(const std::string &bytes);
    /** Loads a demo file of the disc packs and arms playback of it. */
    void playDiscFile(uint32_t number);
};

/** The host side of demos that is installed. */
const GameDemoHooks &demo_hooks();
/** Ends a recording when a new level starts, and starts one for a played level while one is asked
 *  for. */
void demo_begin_level(GuestCall &call);
/** Adds the record of one tick to the recording, with the header before the first. */
void demo_record_tick(GuestCall &call);
/** The look word of the record that playback reads next. Zero past the end, for a demo of the disc
 *  and for one of more players, which no recorder of the host writes. */
uint32_t demo_next_look(const GuestCall &call);
