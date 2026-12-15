// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_environment.h"

_Static_assert(sizeof(SoundBuffer) == 16 && sizeof(SoundCommand) == 8, "sound layouts");

uint32_t dfs_viewportFlags(unsigned players) {
    return players <= 4 ? ((1u << players) - 1) << 24 : 0;
}

uint32_t dfs_corpseFlags(uint32_t flags) {
    return flags & 0x100 ? flags & ~1u : flags | 1;
}

float dfs_rotateProp(float angle, float frames, float speed, int wrapZero) {
    angle += frames * speed;
    if (speed > 0)
        return angle >= 360.0f ? angle - 360.0f : angle;
    return (wrapZero ? angle <= 0 : angle < 0) ? angle + 360.0f : angle;
}

void dfs_addSpawn(uint32_t *entry, int32_t *count, int limit, uint32_t prop, uint32_t pad) {
    // The guest writes the pair before testing the count.
    entry[0] = pad;
    entry[1] = prop;
    if (*count < limit)
        ++*count;
}

void dfs_controlFlag(uint16_t *flags, uint16_t mask, int enabled) {
    *flags = enabled ? *flags | mask : *flags & ~mask;
}

void dfs_resetBuffer(SoundBuffer *buffer) {
    buffer->current = buffer->start;
    buffer->remaining = buffer->size;
}

void dfs_deleteInstance(uint32_t *instance, uint32_t *deleted) {
    instance[7] = instance[0] = 0;
    ++*deleted;
    instance[6] = 0;
}

void dfs_claimItem(uint32_t *item, uint32_t *head, uint32_t *count) {
    *head = item[1];
    --*count;
    item[0] = UINT32_MAX;
}

void dfs_advanceDepth(int32_t *cursor) {
    *cursor = (*cursor + 1) % 3;
}
