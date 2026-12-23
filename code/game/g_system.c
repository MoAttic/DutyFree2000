// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_system.h"
#include "g_bytes.h"
#include "g_util.h"
#include <string.h>

/** The guest byte sizes of the window, the page box and the game memory. */
enum { kWindowBytes = 96, kPageBoxBytes = 24, kGameMemoryBytes = 28 };

/** The byte length of the memory marker, and the width of the screen in pixels. */
enum { kMarkerBytes = 8, kScreenWidth = 640 };

/** The pad buttons the debug camera reads, and the one that switches it to the vertical axis. */
enum {
    kPadModifier = 0x400,
    kPadUp = 0x1000,
    kPadRight = 0x2000,
    kPadDown = 0x4000,
    kPadLeft = 0x8000
};

/** The positions of the steps of a camera move. */
enum {
    kStepDecreaseX = 0,
    kStepIncreaseX = 1,
    kStepIncreaseZ = 2,
    kStepDecreaseZ = 3,
    kStepIncreaseY = 4,
    kStepDecreaseY = 5
};

/** The positions of the right and bottom edges in a rectangle of four numbers. */
enum { kRectRight = 2, kRectBottom = 3 };

/** The rectangle limit before any box is counted, and the tile sizes where the distance steps. */
enum { kRectUnset = 2000, kTileMedium = 3, kTileLarge = 4 };

/** The distance of a tile for each size class. */
static const float kTileDistanceSmall = 10.0f;
static const float kTileDistanceMedium = 15.0f;
static const float kTileDistanceLarge = 19.0f;
static const float kTileDistanceHuge = 50.0f;

/** The degrees of a full turn. */
static const float kFullTurnDegrees = 360.0f;

_Static_assert(sizeof(GameWindow) == kWindowBytes && sizeof(PageBox) == kPageBoxBytes &&
                   sizeof(GameMemory) == kGameMemoryBytes,
               "guest layouts");

/** Gives the memory marker bytes, empty for an early build. */
static const char *marker(int early) {
    return early ? "\0\0\0\0\0\0\0" : "mem_mark";
}
/** Writes the memory marker. */
void dfs_mark(uint8_t *p, int early) {
    bytes_copy(p, marker(early), kMarkerBytes);
}
/** Tells whether the memory marker is in place. */
int dfs_check(const uint8_t *p, int early) {
    return memcmp(p, marker(early), kMarkerBytes) == 0;
}

/** Sets the window back to the screen window. */
void dfs_windowReset(GameWindow *w) {
    w->x = w->sx;
    w->y = w->sy;
    w->scaleX = util_ratio((float)w->x.size, (float)w->sx.size);
    w->scaleY = util_ratio((float)w->y.size, (float)w->sy.size);
    w->wideX = w->wideY = 0;
}
/** Builds an axis from its bounds. */
static Axis axis(int32_t lo, int32_t hi) {
    int32_t size = (int32_t)((uint32_t)hi - (uint32_t)lo + 1u);
    return (Axis){lo, hi, (int32_t)((uint32_t)lo + (uint32_t)hi + 1u) >> 1, size, size >> 1};
}
/** Sets the window to the edges given for a number of local players. */
void dfs_windowSet(GameWindow *w, const WindowEdges *edges, int players) {
    w->x = axis(edges->x, edges->right);
    w->y = axis(edges->y, edges->bottom);
    w->scaleX = util_ratio((float)w->x.size, (float)w->sx.size);
    w->scaleY = util_ratio((float)w->y.size, (float)w->sy.size);
    w->wideX = w->wideY = players >= 2;
}
/** Sets the height of a zoom from its width. */
void dfs_zoom(Zoom *z, int height) {
    z->height = (int32_t)((uint32_t)z->width * (uint32_t)height) / kScreenWidth;
}
/** Moves a zoom a step toward its destination. */
void dfs_zoomTick(Zoom *z, const int32_t *dest, int height) {
    if (z->frames <= 0) {
        return;
    }
    z->x += (dest[0] - z->x) / z->frames;
    z->y += (dest[1] - z->y) / z->frames;
    z->width += (dest[2] - z->width) / z->frames;
    dfs_zoom(z, height);
    --z->frames;
}
/** Gives the draw distance of a tile for its larger side. */
float dfs_tileDistance(int w, int h) {
    int size = w > h ? w : h;
    return size < 2             ? kTileDistanceSmall
           : size < kTileMedium ? kTileDistanceMedium
           : size < kTileLarge  ? kTileDistanceLarge
                                : kTileDistanceHuge;
}
/** Finds the rectangle that holds every page box. */
void dfs_bounds(const PageBox *boxes, int count, int *rect) {
    rect[0] = rect[1] = kRectUnset;
    rect[kRectRight] = rect[kRectBottom] = -1;
    for (int i = 0; i < count; i++) {
        const PageBox *b = boxes + i;
        if (b->x < rect[0]) {
            rect[0] = b->x;
        }
        if (b->y < rect[1]) {
            rect[1] = b->y;
        }
        if (b->x + b->w > rect[kRectRight]) {
            rect[kRectRight] = b->x + b->w;
        }
        if (b->y + b->h > rect[kRectBottom]) {
            rect[kRectBottom] = b->y + b->h;
        }
    }
}
/** Sets a game variable, wrapping or clamping at its range by its flag. */
void dfs_setVariable(GameVariable *v, int value) {
    if (value > v->max) {
        value = v->flags & 1 ? v->max : v->min;
    } else if (value < v->min) {
        value = v->flags & 1 ? v->min : v->max;
    }
    v->value = value;
}
/** Moves a position by the steps of the pad buttons that are held. */
void dfs_translate(float *v, uint32_t buttons, const float *steps) {
    if (buttons & kPadModifier) {
        if (buttons & kPadUp) {
            v[1] += steps[kStepIncreaseY];
        }
        if (buttons & kPadDown) {
            v[1] -= steps[kStepDecreaseY];
        }
    } else {
        if (buttons & kPadUp) {
            v[0] -= steps[kStepDecreaseX];
        }
        if (buttons & kPadDown) {
            v[0] += steps[kStepIncreaseX];
        }
    }
    if (buttons & kPadRight) {
        v[2] += steps[kStepIncreaseZ];
    }
    if (buttons & kPadLeft) {
        v[2] -= steps[kStepDecreaseZ];
    }
}
/** Turns an angle in degrees by the pad buttons that are held and wraps it to a full turn. */
void dfs_rotate(float *v, uint32_t buttons) {
    if (buttons & kPadRight) {
        *v += 1;
    }
    if (buttons & kPadLeft) {
        *v -= 1;
    }
    if (*v < 0) {
        *v += kFullTurnDegrees;
    }
    if (*v >= kFullTurnDegrees) {
        *v -= kFullTurnDegrees;
    }
}
