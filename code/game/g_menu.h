// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** The number of front end players and the sizes of the arrays in their state. */
enum { FrontPlayers = 4, FrontFieldCount = 5, FrontTailCount = 4 };

/** The front end state of one player, as the guest lays it out. */
typedef struct {
    uint32_t fields[FrontFieldCount], pages, next, tail[FrontTailCount];
} FrontState;

/** One route node of the hall search, linked to the next one. */
typedef struct {
    int16_t next, parent, pad, dest;
    float cost, estimate;
} HallRoute;

/** The number of route nodes the hall search owns. */
enum { RouteCount = 1000 };
void dfs_toggle(uint32_t *flag, uint32_t *exclusive);
void dfs_frontRestart(FrontState *players);
void dfs_initRoutes(HallRoute *routes);
uint32_t dfs_sectorWord(const uint8_t *bytes);
#ifdef __cplusplus
}
#endif
