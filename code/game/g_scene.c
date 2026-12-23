// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_scene.h"
#include "g_util.h"

void dfs_rotateBounds(SceneBounds *box, const float *offset, unsigned rotation) {
    if (rotation > 3)
        return;
    while (rotation--) {
        float x = box->min[0], right = box->max[0];
        box->min[0] = -box->max[2];
        box->max[0] = -box->min[2];
        box->min[2] = x;
        box->max[2] = right;
    }
    for (int i = 0; i < 3; i++) {
        box->min[i] += offset[i];
        box->max[i] += offset[i];
    }
}

void dfs_initBounds(SceneBounds *box, float limit) {
    for (int i = 0; i < 3; i++) {
        box->min[i] = limit;
        box->max[i] = -limit;
    }
}

static void extend(SceneBounds *box, const float *point, float height) {
    for (int i = 0; i < 3; i++) {
        float high = i == 1 ? height : point[i];
        if (point[i] < box->min[i])
            box->min[i] = point[i];
        if (high > box->max[i])
            box->max[i] = high;
    }
}

void dfs_extendBounds(SceneBounds *box, const float *points, unsigned count) {
    for (unsigned i = 0; i < count; i++, points += 3)
        extend(box, points, points[1]);
}

void dfs_wallBounds(SceneBounds *box, const SceneWall *wall) {
    extend(box, wall->start, wall->height);
    extend(box, wall->end, wall->endHeight);
}

void dfs_transformPoints(float *points, unsigned count, unsigned stride, float matrix[4][4]) {
    for (unsigned i = 0; i < count; i++)
        util_matrixVecMul(matrix, points + i * stride);
}

void dfs_addLights(uint32_t *lights, int32_t *count, uint32_t base, int number) {
    for (int i = 0; i < number && *count < 300; i++) {
        lights[i] = base + 152 * i;
        ++*count;
    }
}

void dfs_transformWall(SceneWall *wall, float matrix[4][4], float height) {
    util_matrixVecMul(matrix, wall->start);
    util_matrixVecMul(matrix, wall->end);
    wall->height += height;
    wall->endHeight += height;
}

void dfs_keyFrames(float frame, float end, const int32_t *keys, int count, int *lo, int *hi) {
    *lo = *hi = 0;
    if (frame == 0 || count == 1)
        return;
    if (frame == end) {
        *lo = *hi = count - 1;
        return;
    }
    for (int i = count - 2; i >= 0; i--) {
        float t = util_cvtSW(keys[i]) / 60.0f;
        if (t < frame) {
            *lo = i;
            *hi = i + 1;
            return;
        }
        if (t == frame) {
            *lo = *hi = i;
            return;
        }
    }
}

GameTime dfs_gameTime(int ticks, int rate) {
    int seconds = ticks / rate;
    int minutes = seconds / 60;
    int hours = minutes / 60;
    return (GameTime){minutes, seconds % 60, (ticks % rate) / (rate / 10),
                      hours >= 100 ? 99 : hours};
}
