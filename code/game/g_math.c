// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
// Portable forms of matched Decomp utility and object helpers.
#include "g_math.h"
#include "g_bytes.h"
#include "g_util.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/** Index of the fourth matrix component and of the last quaternion component. */
enum { kMatrixW = 3, kQuatLast = 3, kQuatSize = 4 };

/** The byte size of one sort item and the sorting key stride in words. */
enum { kSortItemBytes = 8 };

/** The float bit layout the euler scale works on. */
enum { kFloatExponentShift = 23, kFloatExponentMask = 255, kFloatExponentBias = 127 };

static const float kGuestFovDegrees = 60.0f;

/** Builds the quaternion of a rotation about one axis from its cosine and sine. */
void dfs_axisQuaternion(float *q, unsigned axis, float cosine, float sine) {
    q[0] = cosine;
    for (unsigned i = 1; i <= kQuatLast; i++) {
        q[i] = axis == i ? sine : 0.0f;
    }
}

/** Writes the guest addresses of the sort items in descending key order. SortItem is a signed key
 * and a padding word. Preserve guest pointer aliases. */
void dfs_bubbleSort(const int32_t *items, uint32_t *out, int n, uint32_t base) {
    if (n <= 0) {
        return;
    }
    unsigned char *used = calloc((size_t)n, 1);
    if (!used) {
        abort();
    }
    for (int i = 0; i < n; i++) {
        int best = 0, max = INT32_MIN;
        for (int j = 0; j < n; j++) {
            const int32_t key = items[(size_t)2 * (size_t)j];
            if (!used[j] && key > max) {
                max = key;
                best = j;
            }
        }
        out[i] = base + (unsigned)kSortItemBytes * (unsigned)best;
        used[best] = 1;
    }
    free(used);
}

static _Atomic float view_scale = 1.0f;
static _Atomic int view_fov = 0;

/** Sets the widescreen aspect scale and the field of view override within their bounds. */
void dfs_viewSet(float aspect_scale, int fov_degrees) {
    if (!(aspect_scale >= 1.0f)) {
        aspect_scale = 1.0f;
    }
    if (aspect_scale > DFS_VIEW_MAX_SCALE) {
        aspect_scale = DFS_VIEW_MAX_SCALE;
    }
    if (fov_degrees > 0) {
        if (fov_degrees < DFS_VIEW_MIN_FOV) {
            fov_degrees = DFS_VIEW_MIN_FOV;
        }
        if (fov_degrees > DFS_VIEW_MAX_FOV) {
            fov_degrees = DFS_VIEW_MAX_FOV;
        }
    } else {
        fov_degrees = 0;
    }
    view_scale = aspect_scale;
    view_fov = fov_degrees;
}

/** Gives the widescreen aspect scale that is currently set. */
float dfs_viewAspectScale(void) {
    return view_scale;
}

/** Gives the field of view override in degrees, zero when none is set. */
int dfs_viewFovOverride(void) {
    return view_fov;
}

/** Gives the field of view in degrees for what the game asked for under the override. */
float dfs_viewFov(float guest_degrees) {
    int fov = view_fov;
    if (fov <= 0) {
        return guest_degrees;
    }
    if (!(guest_degrees > 0.0f)) {
        return (float)fov;
    }
    // Proportional to the 60 degrees of the normal view, so a sniper scope or weapon zoom keeps its
    // ratio.
    float scaled = guest_degrees * (float)fov / kGuestFovDegrees;
    if (scaled < (float)DFS_VIEW_MIN_FOV) {
        scaled = (float)DFS_VIEW_MIN_FOV;
    }
    if (scaled > (float)DFS_VIEW_MAX_FOV) {
        scaled = (float)DFS_VIEW_MAX_FOV;
    }
    return scaled;
}

/** Widens a horizontal tangent once for the current aspect scale. */
float dfs_viewTanX(float tan_x, float last[2]) {
    const float scale = view_scale;
    if (tan_x == last[0] && scale == last[1]) {
        return tan_x;
    }
    last[0] = tan_x * scale;
    last[1] = scale;
    return last[0];
}
