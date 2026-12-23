// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** The sizes of the name, preference and statistics arrays of a save profile. */
enum { SignonNameBytes = 32, SignonPreferenceBytes = 96, SignonStatWords = 701 };

/** One save profile, as the guest lays it out. */
typedef struct {
    uint8_t name[SignonNameBytes], preferences[SignonPreferenceBytes];
    uint32_t settings, stats[SignonStatWords];
} Signon;

/** A rectangle given by its two corners. */
typedef struct {
    int32_t x0, y0, x1, y1;
} BoxRect;

/** A box that grows from the center of its rectangle over a few frames. */
typedef struct {
    BoxRect rect;
    int32_t fill, x, y, w, h, timer;
} ZoomBox;

/** The animated light of a room. */
typedef struct {
    uint32_t mode;
    float speed, phase;
    uint32_t mask, col1, col2, cur;
} RoomLight;

/** The guest loop a native routine advances between its reads. */
typedef struct {
    void *runtime;
    void (*advance)(void *);
} GuestLoop;
int dfs_hasMines(GuestLoop loop, const uint32_t *mines);
int dfs_signonCount(GuestLoop loop, const Signon *profiles, int limit, int findFree);
int dfs_memoryProfiles(GuestLoop loop, const Signon *profiles, const uint32_t *info);
int dfs_cardCount(GuestLoop loop, const int32_t *cards);
int dfs_iconClusters(uint32_t size, int early);
void dfs_zoomboxInit(ZoomBox *box, const BoxRect *rect, int fill);
void dfs_zoomboxSet(ZoomBox *box, const BoxRect *rect, int fill);
void dfs_zoomboxTick(ZoomBox *box);
#ifdef __cplusplus
}
#endif
