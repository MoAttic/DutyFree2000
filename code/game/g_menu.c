// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_menu.h"

/** The guest byte sizes of the front state and of a hall route, and the bits of one byte. */
enum { kFrontStateBytes = 44, kHallRouteBytes = 16, kByteBits = 8, kSectorWordBytes = 4 };

_Static_assert(sizeof(FrontState) == kFrontStateBytes, "Front state layout");
_Static_assert(sizeof(HallRoute) == kHallRouteBytes, "Hall route layout");

/** Flips a flag and clears the exclusive flag when there is one. */
void dfs_toggle(uint32_t *flag, uint32_t *exclusive) {
    if (exclusive) {
        *exclusive = 0;
    }
    *flag = 1u - *flag;
}

/** Clears the pages and the next screen of every player. */
void dfs_frontRestart(FrontState *players) {
    for (int i = 0; i < FrontPlayers; ++i) {
        players[i].pages = 0;
        players[i].next = 0;
    }
}

/** Links the route nodes in a chain that ends with a terminator. */
void dfs_initRoutes(HallRoute *routes) {
    for (int i = 0; i < RouteCount - 1; ++i) {
        routes[i].next = (int16_t)(i + 1);
    }
    routes[RouteCount - 1].next = -1;
}

/** Reads a little endian word from four bytes of a sector. */
uint32_t dfs_sectorWord(const uint8_t *bytes) {
    uint32_t word = 0;
    for (unsigned i = 0; i < kSectorWordBytes; ++i) {
        word |= (uint32_t)bytes[i] << (i * kByteBits);
    }
    return word;
}
