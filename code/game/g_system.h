// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t at, end, free;
} Arena;
typedef struct {
    Arena eternal, level;
    uint32_t local;
} GameMemory;
typedef struct {
    int32_t lo, hi, center, size, half;
} Axis;
typedef struct {
    Axis x, y, sx, sy;
    float scaleX, scaleY;
    int32_t wideX, wideY;
} GameWindow;
typedef struct {
    int32_t type, x, y;
} Cursor;
typedef struct {
    int32_t x, y, width, height, frames;
} Zoom;
typedef struct {
    uint16_t x, y, w, h, id, flags;
    uint32_t data[3];
} PageBox;
typedef struct {
    int32_t value, min, max;
    uint32_t flags, display, change, name;
} GameVariable;
void dfs_mark(uint8_t *p, int early);
int dfs_check(const uint8_t *p, int early);
void dfs_windowReset(GameWindow *w);
void dfs_windowSet(GameWindow *w, int x, int y, int right, int bottom, int players);
void dfs_zoom(Zoom *z, int height);
void dfs_zoomTick(Zoom *z, const int32_t *dest, int height);
float dfs_tileDistance(int w, int h);
void dfs_bounds(const PageBox *boxes, int count, int *rect);
void dfs_setVariable(GameVariable *v, int value);
void dfs_translate(float *v, uint32_t buttons, const float *steps);
void dfs_rotate(float *v, uint32_t buttons);
#ifdef __cplusplus
}
#endif
