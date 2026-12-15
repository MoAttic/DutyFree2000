// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_menu.h"

_Static_assert(sizeof(FrontState) == 44, "Front state layout");
_Static_assert(sizeof(HallRoute) == 16, "Hall route layout");

void dfs_toggle(uint32_t *flag, uint32_t *exclusive) {
    if (exclusive)
        *exclusive = 0;
    *flag = 1u - *flag;
}

void dfs_frontRestart(FrontState *players) {
    for (int i = 0; i < 4; ++i) {
        players[i].pages = 0;
        players[i].next = 0;
    }
}

void dfs_initRoutes(HallRoute *routes) {
    for (int i = 0; i < RouteCount - 1; ++i)
        routes[i].next = i + 1;
    routes[RouteCount - 1].next = -1;
}

uint32_t dfs_sectorWord(const uint8_t *bytes) {
    return bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}
