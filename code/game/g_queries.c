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
