// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** One guest sound ring buffer with its cursor and the bytes left to play. */
typedef struct {
    uint32_t start, size, current, remaining;
} SoundBuffer;
/** One sound hardware command word pair with its register. */
typedef struct {
    uint16_t command, reg;
    uint32_t value;
} SoundCommand;

uint32_t dfs_viewportFlags(unsigned players);
uint32_t dfs_corpseFlags(uint32_t flags);
float dfs_rotateProp(float angle, float frames, float speed, int wrapZero);
void dfs_addSpawn(uint32_t *entry, int32_t *count, int limit, uint32_t prop, uint32_t pad);
void dfs_controlFlag(uint16_t *flags, uint16_t mask, int enabled);
void dfs_resetBuffer(SoundBuffer *buffer);
void dfs_deleteInstance(uint32_t *instance, uint32_t *deleted);
void dfs_claimItem(uint32_t *item, uint32_t *head, uint32_t *count);
void dfs_advanceDepth(int32_t *cursor);

#ifdef __cplusplus
}
#endif
