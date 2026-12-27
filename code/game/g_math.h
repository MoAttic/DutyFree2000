// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
/** The side of the guest matrices, the number of components of a vector and of a quaternion. */
enum { MathMatrixSize = 4, MathVectorSize = 3, MathQuatSize = 4 };

/** The guest trigonometry routines and the context they run in. */
typedef struct {
    void *context;
    float (*call)(void *, uint32_t, float);
    uint32_t sine, cosine, arcsine, arccosine;
} GuestTrig;

// The host view. aspect_scale is how much wider than 4 by 3 the picture is shown (one is the
// original) and fov_degrees is the vertical field of view, zero for the one the game asks for. Call
// from the guest thread.
#define DFS_VIEW_MAX_SCALE 4.0f
#define DFS_VIEW_MIN_FOV 10
#define DFS_VIEW_MAX_FOV 150
void dfs_viewSet(float aspect_scale, int fov_degrees);
float dfs_viewAspectScale(void);
// The field of view in degrees to use for what the game asked for. With no override it is
// guest_degrees. With one set it is guest_degrees times the override over 60, clamped to the safe
// bounds, so a zoomed view keeps its ratio. A guest value of zero or less gives the override
// itself.
float dfs_viewFov(float guest_degrees);
// The set field of view in degrees, zero when the game's own is used.
int dfs_viewFovOverride(void);
// Widens a horizontal tangent the guest just wrote. last holds the value returned and the scale it
// used, zeroed at first, so a value already widened at the current scale is never widened twice.
float dfs_viewTanX(float tan_x, float last[2]);
void dfs_axisQuaternion(float *q, unsigned axis, float cosine, float sine);
void dfs_bubbleSort(const int32_t *items, uint32_t *out, int n, uint32_t base);
