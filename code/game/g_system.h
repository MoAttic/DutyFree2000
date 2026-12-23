// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** The number of data words of a menu page box. */
enum { PageBoxDataWords = 3 };

/** One memory arena as a position, an end and the free bytes. */
typedef struct {
    uint32_t at, end, free;
} Arena;

/** The eternal and level arenas and the local memory. */
typedef struct {
    Arena eternal, level;
    uint32_t local;
} GameMemory;

/** One axis of a window, with its bounds, center, size and half size. */
typedef struct {
    int32_t lo, hi, center, size, half;
} Axis;

/** The window of the game, its screen window and the scale between them. */
typedef struct {
    Axis x, y, sx, sy;
    float scaleX, scaleY;
    int32_t wideX, wideY;
} GameWindow;

/** The position and the kind of a menu cursor. */
typedef struct {
    int32_t type, x, y;
} Cursor;

/** A zoom of a view toward a destination over a number of frames. */
typedef struct {
    int32_t x, y, width, height, frames;
} Zoom;

/** One box of a menu page with its position, size, id, flags and data. */
typedef struct {
    uint16_t x, y, w, h, id, flags;
    uint32_t data[PageBoxDataWords];
} PageBox;

/** One game variable with its value, its range and the words that describe it. */
typedef struct {
    int32_t value, min, max;
    uint32_t flags, display, change, name;
} GameVariable;

/** The edges of a window in screen pixels. */
typedef struct {
    int x, y, right, bottom;
} WindowEdges;

void dfs_mark(uint8_t *p, int early);
int dfs_check(const uint8_t *p, int early);
void dfs_windowReset(GameWindow *w);
void dfs_windowSet(GameWindow *w, const WindowEdges *edges, int players);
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
