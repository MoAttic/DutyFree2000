// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

float dfs_particleScale(int players);
int32_t dfs_particleCount(int players, int32_t count);
int32_t dfs_particleRate(int players, float rate);

typedef struct {
    int32_t width, height;
    uint32_t mask;
    uint8_t order[32];
} TextureSize;

typedef struct {
    uint32_t used, flags, layout;
} TexturePage;

typedef struct {
    uint32_t entries, textures;
    TexturePage pages[512];
    uint8_t flags[512];
    uint32_t next, start;
    int32_t count, max;
} TextureBuffer;

uint32_t dfs_bufferWidth(uint32_t width, uint8_t flags);
int dfs_nextPosition(TextureBuffer *buffer, const TextureSize *sizes, uint32_t base,
                     uint32_t *texture, int palette);
#ifdef __cplusplus
}
#endif
