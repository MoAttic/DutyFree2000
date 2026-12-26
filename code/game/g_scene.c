// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_scene.h"
#include "g_util.h"
#include <stddef.h>

/** The most quarter turns a bounds rotation accepts, the light table limit and the byte size of
 * one light. */
enum { kMaxRotation = 3, kMaxLights = 300, kLightBytes = 152 };

/** The key frame tick rate, and the units of the game clock. */
enum {
    kKeyTicksPerSecond = 60,
    kSecondsPerMinute = 60,
    kMinutesPerHour = 60,
    kTenthsPerSecond = 10,
    kHoursLimit = 100
};

/** Turns the bounds by quarter turns about the vertical axis and moves them by an offset. */
void dfs_rotateBounds(SceneBounds *box, const float *offset, unsigned rotation) {
    if (rotation > kMaxRotation) {
        return;
    }
    while (rotation--) {
        float x = box->min[0], right = box->max[0];
        box->min[0] = -box->max[2];
        box->max[0] = -box->min[2];
        box->min[2] = x;
        box->max[2] = right;
    }
    for (int i = 0; i < MathVectorSize; i++) {
        box->min[i] += offset[i];
        box->max[i] += offset[i];
    }
}

/** Resets a box so that any point extends it. */
void dfs_initBounds(SceneBounds *box, float limit) {
    for (int i = 0; i < MathVectorSize; i++) {
        box->min[i] = limit;
        box->max[i] = -limit;
    }
}

/** Grows a box to hold a point, using a separate top for the vertical axis. */
static void extend(SceneBounds *box, const float *point, float height) {
    for (int i = 0; i < MathVectorSize; i++) {
        float high = i == 1 ? height : point[i];
        if (point[i] < box->min[i]) {
            box->min[i] = point[i];
        }
        if (high > box->max[i]) {
            box->max[i] = high;
        }
    }
}

/** Grows a box to hold a list of points. */
void dfs_extendBounds(SceneBounds *box, const float *points, unsigned count) {
    for (unsigned i = 0; i < count; i++, points += MathVectorSize) {
        extend(box, points, points[1]);
    }
}

/** Grows a box to hold both ends of a wall. */
void dfs_wallBounds(SceneBounds *box, const SceneWall *wall) {
    extend(box, wall->start, wall->height);
    extend(box, wall->end, wall->endHeight);
}

/** Transforms a strided list of points by a matrix. */
void dfs_transformPoints(float *points, unsigned count, unsigned stride,
                         float matrix[MathMatrixSize][MathMatrixSize]) {
    for (unsigned i = 0; i < count; i++) {
        util_matrixVecMul(matrix, points + (size_t)i * stride);
    }
}

/** Adds lights from a base address while the light table has room. */
void dfs_addLights(uint32_t *lights, int32_t *count, uint32_t base, int number) {
    for (int i = 0; i < number && *count < kMaxLights; i++) {
        lights[i] = base + kLightBytes * (uint32_t)i;
        ++*count;
    }
}

/** Transforms both ends of a wall by a matrix and raises it by a height. */
void dfs_transformWall(SceneWall *wall, float matrix[MathMatrixSize][MathMatrixSize],
                       float height) {
    util_matrixVecMul(matrix, wall->start);
    util_matrixVecMul(matrix, wall->end);
    wall->height += height;
    wall->endHeight += height;
}

/** Finds the pair of key frames around a frame, searching backwards from the last key. */
void dfs_keyFrames(const KeyFrameQuery *query, int *lo, int *hi) {
    const float frame = query->frame;
    const int count = query->count;
    *lo = *hi = 0;
    if (frame == 0 || count == 1) {
        return;
    }
    if (frame == query->end) {
        *lo = *hi = count - 1;
        return;
    }
    for (uint32_t above = count > 1 ? (uint32_t)count - 1u : 0u; above > 0; above--) {
        const uint32_t i = above - 1u;
        float t = util_cvtSW(query->keys[i]) / (float)kKeyTicksPerSecond;
        if (t < frame) {
            *lo = (int)i;
            *hi = (int)above;
            return;
        }
        if (t == frame) {
            *lo = *hi = (int)i;
            return;
        }
    }
}

/** Splits a tick count into the parts of the game clock. */
GameTime dfs_gameTime(int ticks, int rate) {
    int seconds = ticks / rate;
    int minutes = seconds / kSecondsPerMinute;
    int hours = minutes / kMinutesPerHour;
    return (GameTime){minutes, seconds % kSecondsPerMinute,
                      (ticks % rate) / (rate / kTenthsPerSecond),
                      hours >= kHoursLimit ? kHoursLimit - 1 : hours};
}
