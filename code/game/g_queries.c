// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_queries.h"
#include <string.h>

int dfs_intersects(const SceneBounds *box, const SceneBounds *query, QueryBox kind) {
    for (int axis = 0; axis < 3; ++axis) {
        if (query->max[axis] < box->min[axis])
            return 0;
        if (axis == 1 && kind == FloorXZ)
            continue;
        float lower = axis == 1 && kind == FloorBox ? query->max[axis] : query->min[axis];
        if (box->max[axis] < lower)
            return 0;
    }
    return 1;
}

int dfs_insideFloor(const float vertices[][3], unsigned n, const float *pos) {
    int inside = 0;
    for (unsigned i = 0, j = n - 1; i < n; j = i++) {
        const float *a = vertices[j], *b = vertices[i];
        int above = pos[2] <= b[2];
        if ((pos[2] <= a[2]) != above &&
            (((a[0] - b[0]) * (b[2] - pos[2]) >= (b[0] - pos[0]) * (a[2] - b[2])) == above))
            inside ^= 1;
    }
    return inside;
}

void dfs_modelview(float out[4][4], const float left[4][4], const float right[4][4]) {
    float product[4][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            product[i][j] = left[0][j] * right[i][0] + left[1][j] * right[i][1] +
                            left[2][j] * right[i][2] + left[3][j] * right[i][3];
    memcpy(out, product, sizeof product);
}

void dfs_relocateParts(uint32_t parts[][20], int count, uint32_t base) {
    for (int i = 0; i < count; ++i) {
        for (int j = 2; j <= 18; ++j)
            if (j != 17 && parts[i][j])
                parts[i][j] += base;
        parts[i][19] = 0;
    }
}

uint32_t dfs_allowedCheats(const uint32_t defs[][3], uint32_t unlocked, uint32_t mode) {
    uint32_t mask = 0;
    for (unsigned i = 0; i < 15; ++i)
        if (defs[i][1] & (mode == 7 ? 1 : 2))
            mask |= 1u << i;
    return mask & unlocked;
}
