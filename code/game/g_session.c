// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_session.h"

_Static_assert(sizeof(Signon) == 2936 && sizeof(ZoomBox) == 40 && sizeof(RoomLight) == 28,
               "guest layouts");

int dfs_hasMines(GuestLoop loop, const uint32_t *mines) {
    for (int i = 0; i < 20; i++) {
        if (i)
            loop.advance(loop.runtime);
        if (mines[i])
            return 1;
    }
    return 0;
}

int dfs_signonCount(GuestLoop loop, const Signon *profiles, int limit, int findFree) {
    // The free-slot search branches before reading the next name.
    // The count branches only after finding a nonempty name.
    for (int i = 0; i < limit; ++i) {
        if (i && findFree)
            loop.advance(loop.runtime);
        if (!profiles[i].name[0])
            return i;
        if (i && !findFree)
            loop.advance(loop.runtime);
    }
    return findFree ? -1 : limit;
}
int dfs_memoryProfiles(GuestLoop loop, const Signon *profiles, const uint32_t *info) {
    int count = 0;
    for (int i = 0; i < 144 && profiles[i].name[0]; i++) {
        if (i)
            loop.advance(loop.runtime);
        count += info[2 * i] == 8;
    }
    return count;
}
int dfs_cardCount(GuestLoop loop, const int32_t *cards) {
    int count = 0;
    for (int i = 0; i < 8; i++) {
        if (i)
            loop.advance(loop.runtime);
        count += cards[i] >= 4;
    }
    return count;
}
int dfs_iconClusters(uint32_t size, int early) {
    uint32_t rounded = (size + 1023) & ~1023u;
    return (int32_t)(rounded * (early ? 3 : 1) + 1024) >> 10;
}
void dfs_zoomboxInit(ZoomBox *box, const BoxRect *rect, int fill) {
    box->rect = *rect;
    box->fill = fill;
    box->timer = 10;
}
void dfs_zoomboxSet(ZoomBox *box, const BoxRect *rect, int fill) {
    box->rect = *rect;
    box->x = rect->x0;
    box->y = rect->y0;
    box->w = rect->x1 - rect->x0 + 1;
    box->h = rect->y1 - rect->y0 + 1;
    box->fill = fill;
    box->timer = 0;
}
void dfs_zoomboxTick(ZoomBox *box) {
    int w = box->rect.x1 - box->rect.x0, h = box->rect.y1 - box->rect.y0;
    int cx = box->rect.x0 + w / 2, cy = box->rect.y0 + h / 2;
    if (box->timer) {
        w = w * (11 - box->timer) / 10;
        h = h * (11 - box->timer) / 10;
        --box->timer;
    }
    box->x = cx - w / 2;
    box->y = cy - h / 2;
    box->w = w;
    box->h = h;
}
