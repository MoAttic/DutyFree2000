// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_move.h"
#include "g_util.h"
#include <math.h>

/** The positions of the start and end coordinates in a wall record. */
enum { kWallStartX = 1, kWallStartZ = 3, kWallEndX = 5, kWallEndZ = 7 };

/** Gives the height of the floor triangle at a point on the ground plane. */
float move_floor_height(const float *a, const float *b, const float *c, float x, float z) {
    float ab[MathVectorSize], bc[MathVectorSize];
    for (int i = 0; i < MathVectorSize; ++i) {
        ab[i] = b[i] - a[i];
        bc[i] = c[i] - b[i];
    }
    float nx = ab[1] * bc[2] - bc[1] * ab[2];
    float ny = ab[2] * bc[0] - bc[2] * ab[0];
    float nz = ab[0] * bc[1] - bc[0] * ab[1];
    float plane = nx * a[0] + ny * a[1] + nz * a[2];
    return util_ratio(plane - nx * x - nz * z, ny);
}

/** Gives the squared distance from a position to a wall and its normal when it is close. */
float move_wall_distance_sq(const float *pos, const float *wall, float *normal, float limit,
                            float backface) {
    float ex = wall[kWallEndX] - wall[kWallStartX], ez = wall[kWallEndZ] - wall[kWallStartZ];
    float dx = pos[0] - wall[kWallStartX], dz = pos[2] - wall[kWallStartZ];
    if (ez * dx + -ex * dz < 0.0f) {
        return backface;
    }

    float dot = dx * ex + dz * ez;
    float length_sq = ex * ex + ez * ez;
    if (dot > 0.0f) {
        float t = dot >= length_sq ? 1.0f : dot / length_sq;
        dx -= t * ex;
        dz -= t * ez;
    }
    float distance = dx * dx + dz * dz;
    if (normal && distance < limit) {
        float length = sqrtf(length_sq);
        normal[0] = util_ratio(ez, length);
        normal[1] = util_ratio(-ex, length);
    }
    return distance;
}
