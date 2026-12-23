// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** Array sizes of the guest texture buffer records. */
enum { TextureOrderSlots = 32, TexturePageCount = 512 };

float dfs_particleScale(int players);
int32_t dfs_particleCount(int players, int32_t count);
int32_t dfs_particleRate(int players, float rate);

/** One texture size class with its occupancy mask and the order its slots are tried in. */
typedef struct {
    int32_t width, height;
    uint32_t mask;
    uint8_t order[TextureOrderSlots];
} TextureSize;

/** One page of the texture buffer with its used bits, flags and size layout. */
typedef struct {
    uint32_t used, flags, layout;
} TexturePage;

/** The texture buffer pages with the cursor state the guest keeps beside them. */
typedef struct {
    uint32_t entries, textures;
    TexturePage pages[TexturePageCount];
    uint8_t flags[TexturePageCount];
    uint32_t next, start;
    int32_t count, max;
} TextureBuffer;

uint32_t dfs_bufferWidth(uint32_t width, uint8_t flags);
int dfs_nextPosition(TextureBuffer *buffer, const TextureSize *sizes, uint32_t base,
                     uint32_t *texture, int palette);
#ifdef __cplusplus
}
#endif
