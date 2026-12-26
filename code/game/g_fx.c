// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_fx.h"
#include "g_util.h"
#include <stddef.h>

/** Particle scale of the three and four player split screens. */
static const float kQuarterParticleScale = 0.25f;

/** Player counts that change the particle scale. */
enum { kTwoPlayers = 2, kThreePlayers = 3, kFourPlayers = 4 };

/** Texture buffer geometry: page grid, slots per page and the palette rows that fit a page. */
enum {
    kPageWidthTexels = 128,
    kPageHeightTexels = 64,
    kSlotsPerPage = 32,
    kPaletteRowsPerPage = 8,
    kPaletteRowSlots = 4,
    kPageFlagsTaken = 3,
    kSlotShiftMask = 31
};

/** Buffer width rule: the width above which the width is counted in units of the shift. */
enum { kBufferWidthLimit = 64, kBufferWidthShift = 6 };

/** Guest texture record words and the size class table the lookup walks. */
enum {
    kTextureSizeWord = 0,
    kTextureWidthWord = 1,
    kTextureReserveWord = 4,
    kTexturePaletteWord = 6,
    kTextureFormatWord = 9,
    kTextureSizeShift = 16,
    kTextureSizeClasses = 28,
    kTextureMinEdge = 16
};

/** Results of looking for a page that already holds the same layout. */
enum { kReserveNone = -1, kReserveDenied = 0, kReservePlaced = 1 };

/** Scales a particle count by the split screen the players share. */
float dfs_particleScale(int players) {
    if (players == kTwoPlayers) {
        return 0.5f;
    }
    if (players == kThreePlayers || players == kFourPlayers) {
        return kQuarterParticleScale;
    }
    return 1.0f;
}

/** Applies the split screen particle scale to a count. */
int32_t dfs_particleCount(int players, int32_t count) {
    return util_cvtWS(dfs_particleScale(players) * util_cvtSW(count));
}

/** Applies the split screen particle scale to an emission rate. */
int32_t dfs_particleRate(int players, float rate) {
    return dfs_particleCount(players, util_cvtWS(rate));
}

/** Gives the width of a buffer entry in its page units. */
uint32_t dfs_bufferWidth(uint32_t width, uint8_t flags) {
    return width > kBufferWidthLimit ? width >> kBufferWidthShift : 1 + (flags & 1u);
}

/** Claims the next palette row of a page that is free for palettes. */
static int palettePosition(TextureBuffer *buffer, uint32_t *position) {
    int freePage = -1;
    for (uint32_t left = buffer->count > 0 ? (uint32_t)buffer->count : 0u; left > 0; --left) {
        const uint32_t i = left - 1u;
        TexturePage *p = buffer->pages + i;
        if ((p->flags & 1) && p->used < kPaletteRowsPerPage) {
            freePage = (int)i;
            break;
        }
        if (freePage < 0 && !(p->flags & kPageFlagsTaken)) {
            freePage = (int)i;
        }
    }
    if (freePage < 0) {
        return 0;
    }
    TexturePage *p = buffer->pages + freePage;
    p->flags |= 1;
    *position = (buffer->start + (uint32_t)freePage) * kSlotsPerPage + p->used * kPaletteRowSlots;
    ++p->used;
    return 1;
}

/** Counts the pages a texture of one size class spans. */
static int pageSpan(const TextureSize *size) {
    int across = size->width > kPageWidthTexels ? size->width / kPageWidthTexels : 1;
    int down = size->height > kPageHeightTexels ? size->height / kPageHeightTexels : 1;
    return across * down;
}

/** Tells whether the buffer has that many pages from the first one on. */
static bool pagesFit(int first, int span) {
    return (size_t)first + (size_t)span <= TexturePageCount;
}

/** Finds the first free slot of a page that already holds the layout, or minus one. */
static int sharedOffset(const TexturePage *p, const TextureSize *size, uint32_t layout,
                        uint32_t *bits) {
    if (!(p->flags & 2) || p->layout != layout || p->used == UINT32_MAX) {
        return -1;
    }
    for (int j = 0; j < TextureOrderSlots; ++j) {
        unsigned offset = size->order[j];
        *bits = size->mask >> (offset & kSlotShiftMask);
        if (!(p->used & *bits)) {
            return (int)offset;
        }
    }
    return -1;
}

/** Places a texture into a page that already holds its layout when one has room. */
static int reserveShared(TextureBuffer *buffer, const TextureSize *size, uint32_t layout, int span,
                         uint32_t *position) {
    for (int i = 0; i < buffer->count; ++i) {
        TexturePage *p = buffer->pages + i;
        uint32_t bits = 0;
        int offset = sharedOffset(p, size, layout, &bits);
        if (offset < 0) {
            continue;
        }
        if (!pagesFit(i, span)) {
            return kReserveDenied;
        }
        *position = (buffer->start + (uint32_t)i) * kSlotsPerPage + (unsigned)offset;
        for (int k = 0; k < span; ++k) {
            p[k].used |= bits;
            p[k].flags |= 2;
            p[k].layout = layout;
        }
        return kReservePlaced;
    }
    return kReserveNone;
}

/** Finds the first page that is neither used nor claimed by a palette, or minus one. */
static int firstFreePage(const TextureBuffer *buffer) {
    for (int i = 0; i < buffer->count; ++i) {
        if (!(buffer->pages[i].flags & kPageFlagsTaken)) {
            return i;
        }
    }
    return -1;
}

/** Reserves the pages of a texture, sharing a page of the same layout when possible. */
static int reserve(TextureBuffer *buffer, const TextureSize *size, uint32_t layout,
                   uint32_t *position) {
    int span = pageSpan(size);
    int shared = reserveShared(buffer, size, layout, span, position);
    if (shared != kReserveNone) {
        return shared == kReservePlaced;
    }
    int first = firstFreePage(buffer);
    if (first < 0 || !pagesFit(first, span)) {
        return 0;
    }
    *position = (buffer->start + (uint32_t)first) * kSlotsPerPage;
    for (int k = 0; k < span; ++k) {
        buffer->pages[first + k] = (TexturePage){size->mask, 2, layout};
    }
    return 1;
}

/** Chooses where the next texture goes in the buffer and records the size class it used. */
int dfs_nextPosition(TextureBuffer *buffer, const TextureSize *sizes, uint32_t base,
                     uint32_t *texture, int palette) {
    if (palette) {
        return palettePosition(buffer, texture + kTexturePaletteWord);
    }
    unsigned shift = !(texture[kTextureFormatWord] & 1);
    int32_t width = (int32_t)(texture[kTextureWidthWord] << shift);
    int32_t height =
        (int32_t)((1u << shift) << (util_PowerOf2(texture[kTextureSizeWord] >> kTextureSizeShift) &
                                    kSlotShiftMask));
    if (width < kTextureMinEdge) {
        width = kTextureMinEdge;
    }
    if (height < kTextureMinEdge) {
        height = kTextureMinEdge;
    }
    for (int i = 0; i < kTextureSizeClasses; ++i) {
        if (sizes[i].width == width && sizes[i].height == height) {
            return reserve(buffer, sizes + i, base + (uint32_t)i * (uint32_t)sizeof(TextureSize),
                           texture + kTextureReserveWord);
        }
    }
    texture[kTextureReserveWord] = 0;
    return 1;
}
