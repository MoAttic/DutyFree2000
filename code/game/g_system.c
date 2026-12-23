// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_system.h"
#include "g_util.h"
#include <string.h>
_Static_assert(sizeof(GameWindow) == 96 && sizeof(PageBox) == 24 && sizeof(GameMemory) == 28,
               "guest layouts");

static const char *marker(int early) {
    return early ? "\0\0\0\0\0\0\0" : "mem_mark";
}
void dfs_mark(uint8_t *p, int early) {
    memcpy(p, marker(early), 8);
}
int dfs_check(const uint8_t *p, int early) {
    return memcmp(p, marker(early), 8) == 0;
}

void dfs_windowReset(GameWindow *w) {
    w->x = w->sx;
    w->y = w->sy;
    w->scaleX = util_ratio(w->x.size, w->sx.size);
    w->scaleY = util_ratio(w->y.size, w->sy.size);
    w->wideX = w->wideY = 0;
}
static Axis axis(uint32_t lo, uint32_t hi) {
    int32_t size = hi - lo + 1;
    return (Axis){(int32_t)lo, (int32_t)hi, (int32_t)(lo + hi + 1) >> 1, size, size >> 1};
}
void dfs_windowSet(GameWindow *w, int x, int y, int right, int bottom, int players) {
    w->x = axis(x, right);
    w->y = axis(y, bottom);
    w->scaleX = util_ratio(w->x.size, w->sx.size);
    w->scaleY = util_ratio(w->y.size, w->sy.size);
    w->wideX = w->wideY = players >= 2;
}
void dfs_zoom(Zoom *z, int height) {
    z->height = (int32_t)((uint32_t)z->width * height) / 640;
}
void dfs_zoomTick(Zoom *z, const int32_t *dest, int height) {
    if (z->frames <= 0)
        return;
    z->x += (dest[0] - z->x) / z->frames;
    z->y += (dest[1] - z->y) / z->frames;
    z->width += (dest[2] - z->width) / z->frames;
    dfs_zoom(z, height);
    --z->frames;
}
float dfs_tileDistance(int w, int h) {
    int size = w > h ? w : h;
    return size < 2 ? 10.0f : size < 3 ? 15.0f : size < 4 ? 19.0f : 50.0f;
}
void dfs_bounds(const PageBox *boxes, int count, int *rect) {
    rect[0] = rect[1] = 2000;
    rect[2] = rect[3] = -1;
    for (int i = 0; i < count; i++) {
        const PageBox *b = boxes + i;
        if (b->x < rect[0])
            rect[0] = b->x;
        if (b->y < rect[1])
            rect[1] = b->y;
        if (b->x + b->w > rect[2])
            rect[2] = b->x + b->w;
        if (b->y + b->h > rect[3])
            rect[3] = b->y + b->h;
    }
}
void dfs_setVariable(GameVariable *v, int value) {
    if (value > v->max)
        value = v->flags & 1 ? v->max : v->min;
    else if (value < v->min)
        value = v->flags & 1 ? v->min : v->max;
    v->value = value;
}
void dfs_translate(float *v, uint32_t buttons, const float *steps) {
    if (buttons & 0x400) {
        if (buttons & 0x1000)
            v[1] += steps[4];
        if (buttons & 0x4000)
            v[1] -= steps[5];
    } else {
        if (buttons & 0x1000)
            v[0] -= steps[0];
        if (buttons & 0x4000)
            v[0] += steps[1];
    }
    if (buttons & 0x2000)
        v[2] += steps[2];
    if (buttons & 0x8000)
        v[2] -= steps[3];
}
void dfs_rotate(float *v, uint32_t buttons) {
    if (buttons & 0x2000)
        *v += 1;
    if (buttons & 0x8000)
        *v -= 1;
    if (*v < 0)
        *v += 360;
    if (*v >= 360)
        *v -= 360;
}
