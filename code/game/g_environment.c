// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_environment.h"

/** Byte sizes of the sound records the guest lays out. */
enum { kSoundBufferBytes = 16, kSoundCommandBytes = 8 };

/** Viewport layout: the most players a split screen holds and where their bits start. */
enum { kViewportMaxPlayers = 4, kViewportFlagShift = 24 };

/** The corpse flag bit that selects clearing instead of setting the low bit. */
enum { kCorpseFlagClear = 0x100 };

/** Prop rotation: one full turn in degrees. */
static const float kFullTurnDegrees = 360.0f;

/** Word slots of a guest instance and an item record that the helpers touch. */
enum { kInstanceOwnerSlot = 7, kInstanceStateSlot = 6, kItemNextSlot = 1, kDepthLevels = 3 };

_Static_assert(sizeof(SoundBuffer) == kSoundBufferBytes &&
                   sizeof(SoundCommand) == kSoundCommandBytes,
               "sound layouts");

/** Builds the viewport flag bits of a split screen with the given player count. */
uint32_t dfs_viewportFlags(unsigned players) {
    return players <= kViewportMaxPlayers ? ((1u << players) - 1) << kViewportFlagShift : 0;
}

/** Toggles the low corpse bit according to the clear bit of the flags. */
uint32_t dfs_corpseFlags(uint32_t flags) {
    return flags & kCorpseFlagClear ? flags & ~1u : flags | 1;
}

/** Advances a prop rotation by its speed and wraps it into one turn. */
float dfs_rotateProp(float angle, float frames, float speed, int wrapZero) {
    angle += frames * speed;
    if (speed > 0) {
        return angle >= kFullTurnDegrees ? angle - kFullTurnDegrees : angle;
    }
    const int under = wrapZero ? angle <= 0 : angle < 0;
    return under ? angle + kFullTurnDegrees : angle;
}

/** Appends one prop and pad pair to a spawn list while the count stays under the limit. */
void dfs_addSpawn(uint32_t *entry, int32_t *count, int limit, uint32_t prop, uint32_t pad) {
    // The guest writes the pair before testing the count.
    entry[0] = pad;
    entry[1] = prop;
    if (*count < limit) {
        ++*count;
    }
}

/** Sets or clears the bits of a mask in a flag word. */
void dfs_controlFlag(uint16_t *flags, uint16_t mask, int enabled) {
    *flags = enabled ? *flags | mask : *flags & ~mask;
}

/** Rewinds a sound buffer to its start with its full size remaining. */
void dfs_resetBuffer(SoundBuffer *buffer) {
    buffer->current = buffer->start;
    buffer->remaining = buffer->size;
}

/** Clears an instance record and counts it as deleted. */
void dfs_deleteInstance(uint32_t *instance, uint32_t *deleted) {
    instance[kInstanceOwnerSlot] = instance[0] = 0;
    ++*deleted;
    instance[kInstanceStateSlot] = 0;
}

/** Takes an item off the free list and marks its first word as claimed. */
void dfs_claimItem(uint32_t *item, uint32_t *head, uint32_t *count) {
    *head = item[kItemNextSlot];
    --*count;
    item[0] = UINT32_MAX;
}

/** Moves a depth cursor to the next of the three levels. */
void dfs_advanceDepth(int32_t *cursor) {
    *cursor = (*cursor + 1) % kDepthLevels;
}
