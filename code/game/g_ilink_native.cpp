// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_ilink_native.h"
#include "g_joy_native.h"

/** Polls the controllers, which is all that a link without partners does. */
void IlinkUnit::ilinkTick() {
    JoyUnit{{ram, ctx, runtime, globals}}.joyTick();
}

/** Tells the game that the link is ready to tick. */
void IlinkUnit::ilinkOKToTick() {
    result(1);
}

/** Returns the number of local players on the link. */
void IlinkUnit::ilinkGetNumLocalPlayers() {
    result(word(globals.local_count));
}

/** Returns the first local player number on the link. */
void IlinkUnit::ilinkGetStartLocalPlayerNum() {
    result(0);
}

/** Tells the game that this is not a linked game. */
void IlinkUnit::ilinkIsILinkGame() {
    result(0);
}
