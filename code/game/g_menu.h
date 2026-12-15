// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t fields[5], pages, next, tail[4];
} FrontState;

typedef struct {
    int16_t next, parent, pad, dest;
    float cost, estimate;
} HallRoute;

enum { RouteCount = 1000 };
void dfs_toggle(uint32_t *flag, uint32_t *exclusive);
void dfs_frontRestart(FrontState *players);
void dfs_initRoutes(HallRoute *routes);
uint32_t dfs_sectorWord(const uint8_t *bytes);
#ifdef __cplusplus
}
#endif
