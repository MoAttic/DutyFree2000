// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_queries.h"
#include "g_bytes.h"
#include <string.h>

/** The address words of a part that move with its base, the one word that does not, and the
 * last word of the record. */
enum { kPartFirstAddress = 2, kPartLastAddress = 18, kPartPlainWord = 17, kPartEndWord = 19 };

/** The number of cheats and the game mode that unlocks the first of two cheat sets. */
enum { kCheatCount = 15, kCheatSetMode = 7 };

/** The last row and column of a matrix. */
enum { kMatrixW = 3 };

/** Tells whether a query box overlaps a box on the axes the kind of query looks at. */
int dfs_intersects(const SceneBounds *box, const SceneBounds *query, QueryBox kind) {
    for (int axis = 0; axis < MathVectorSize; ++axis) {
        if (query->max[axis] < box->min[axis]) {
            return 0;
        }
        if (axis == 1 && kind == FloorXZ) {
            continue;
        }
        float lower = axis == 1 && kind == FloorBox ? query->max[axis] : query->min[axis];
        if (box->max[axis] < lower) {
            return 0;
        }
    }
    return 1;
}

/** Tells whether a point lies inside a floor polygon on the ground plane. */
int dfs_insideFloor(const float vertices[][QueryVertexWords], unsigned n, const float *pos) {
    int inside = 0;
    for (unsigned i = 0, j = n - 1; i < n; j = i++) {
        const float *a = vertices[j], *b = vertices[i];
        int above = pos[2] <= b[2];
        if ((pos[2] <= a[2]) != above &&
            (((a[0] - b[0]) * (b[2] - pos[2]) >= (b[0] - pos[0]) * (a[2] - b[2])) == above)) {
            inside ^= 1;
        }
    }
    return inside;
}

/** Multiplies two matrices into the model view matrix. */
void dfs_modelview(float out[MathMatrixSize][MathMatrixSize],
                   const float left[MathMatrixSize][MathMatrixSize],
                   const float right[MathMatrixSize][MathMatrixSize]) {
    float product[MathMatrixSize][MathMatrixSize];
    for (int i = 0; i < MathMatrixSize; ++i) {
        for (int j = 0; j < MathMatrixSize; ++j) {
            product[i][j] = left[0][j] * right[i][0] + left[1][j] * right[i][1] +
                            left[2][j] * right[i][2] + left[kMatrixW][j] * right[i][kMatrixW];
        }
    }
    bytes_copy(out, product, sizeof product);
}

/** Moves the address words of every part by a base and clears the last word. */
void dfs_relocateParts(uint32_t parts[][QueryPartWords], int count, uint32_t base) {
    for (int i = 0; i < count; ++i) {
        for (int j = kPartFirstAddress; j <= kPartLastAddress; ++j) {
            if (j != kPartPlainWord && parts[i][j]) {
                parts[i][j] += base;
            }
        }
        parts[i][kPartEndWord] = 0;
    }
}

/** Gives the mask of the cheats that are allowed in a mode and are unlocked. */
uint32_t dfs_allowedCheats(const uint32_t defs[][QueryCheatWords], uint32_t unlocked,
                           uint32_t mode) {
    uint32_t mask = 0;
    for (unsigned i = 0; i < kCheatCount; ++i) {
        if (defs[i][1] & (mode == kCheatSetMode ? 1 : 2)) {
            mask |= 1u << i;
        }
    }
    return mask & unlocked;
}
