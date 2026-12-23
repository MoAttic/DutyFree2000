// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_session.h"
#include <stddef.h>

/** The guest byte sizes of a profile, a zoom box and a room light. */
enum { kSignonBytes = 2936, kZoomBoxBytes = 40, kRoomLightBytes = 28 };

/** The counts the loops walk: mine slots, memory profiles and memory card slots. */
enum { kMineSlots = 20, kProfileLimit = 144, kCardSlots = 8 };

/** The profile marker in the memory info, and the least a card entry needs to count. */
enum { kProfileUsedMarker = 8, kCardMinimum = 4 };

/** The cluster size in bytes and in bits, and the cluster count of an early save. */
enum { kClusterBytes = 1024, kClusterShift = 10, kEarlyClusterFactor = 3 };

/** The frames a zoom box takes to open. */
enum { kZoomFrames = 10 };

_Static_assert(sizeof(Signon) == kSignonBytes && sizeof(ZoomBox) == kZoomBoxBytes &&
                   sizeof(RoomLight) == kRoomLightBytes,
               "guest layouts");

/** Tells whether any mine slot is used, advancing the loop between the slots. */
int dfs_hasMines(GuestLoop loop, const uint32_t *mines) {
    for (int i = 0; i < kMineSlots; i++) {
        if (i) {
            loop.advance(loop.runtime);
        }
        if (mines[i]) {
            return 1;
        }
    }
    return 0;
}

/** Counts the used profiles or finds the first free slot, advancing the loop between reads. */
int dfs_signonCount(GuestLoop loop, const Signon *profiles, int limit, int findFree) {
    // The free-slot search branches before reading the next name.
    // The count branches only after finding a nonempty name.
    for (int i = 0; i < limit; ++i) {
        if (i && findFree) {
            loop.advance(loop.runtime);
        }
        if (!profiles[i].name[0]) {
            return i;
        }
        if (i && !findFree) {
            loop.advance(loop.runtime);
        }
    }
    return findFree ? -1 : limit;
}
/** Counts the memory card profiles that carry the used marker. */
int dfs_memoryProfiles(GuestLoop loop, const Signon *profiles, const uint32_t *info) {
    int count = 0;
    for (int i = 0; i < kProfileLimit && profiles[i].name[0]; i++) {
        if (i) {
            loop.advance(loop.runtime);
        }
        count += info[(size_t)2 * (size_t)i] == kProfileUsedMarker;
    }
    return count;
}
/** Counts the memory card slots that hold enough to count. */
int dfs_cardCount(GuestLoop loop, const int32_t *cards) {
    int count = 0;
    for (int i = 0; i < kCardSlots; i++) {
        if (i) {
            loop.advance(loop.runtime);
        }
        count += cards[i] >= kCardMinimum;
    }
    return count;
}
/** Gives the clusters an icon file takes, with more of them for an early save. */
int dfs_iconClusters(uint32_t size, int early) {
    uint32_t rounded = (size + (kClusterBytes - 1)) & ~(uint32_t)(kClusterBytes - 1);
    return (int32_t)(rounded * (early ? kEarlyClusterFactor : 1) + kClusterBytes) >> kClusterShift;
}
/** Starts a zoom box at its full rectangle with the opening timer set. */
void dfs_zoomboxInit(ZoomBox *box, const BoxRect *rect, int fill) {
    box->rect = *rect;
    box->fill = fill;
    box->timer = kZoomFrames;
}
/** Sets a zoom box to its full rectangle with no zoom left. */
void dfs_zoomboxSet(ZoomBox *box, const BoxRect *rect, int fill) {
    box->rect = *rect;
    box->x = rect->x0;
    box->y = rect->y0;
    box->w = rect->x1 - rect->x0 + 1;
    box->h = rect->y1 - rect->y0 + 1;
    box->fill = fill;
    box->timer = 0;
}
/** Moves a zoom box one frame closer to its full size around its center. */
void dfs_zoomboxTick(ZoomBox *box) {
    int w = box->rect.x1 - box->rect.x0, h = box->rect.y1 - box->rect.y0;
    int cx = box->rect.x0 + w / 2, cy = box->rect.y0 + h / 2;
    if (box->timer) {
        w = w * (kZoomFrames + 1 - box->timer) / kZoomFrames;
        h = h * (kZoomFrames + 1 - box->timer) / kZoomFrames;
        --box->timer;
    }
    box->x = cx - w / 2;
    box->y = cy - h / 2;
    box->w = w;
    box->h = h;
}
