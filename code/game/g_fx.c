// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_fx.h"
#include "g_util.h"

float dfs_particleScale(int players) {
    if (players == 2)
        return 0.5f;
    if (players == 3 || players == 4)
        return 0.25f;
    return 1.0f;
}

int32_t dfs_particleCount(int players, int32_t count) {
    return util_cvtWS(dfs_particleScale(players) * util_cvtSW(count));
}

int32_t dfs_particleRate(int players, float rate) {
    return dfs_particleCount(players, util_cvtWS(rate));
}

uint32_t dfs_bufferWidth(uint32_t width, uint8_t flags) {
    return width > 64 ? width >> 6 : 1 + (flags & 1u);
}

static int palettePosition(TextureBuffer *buffer, uint32_t *position) {
    int freePage = -1;
    for (int i = buffer->count - 1; i >= 0; --i) {
        TexturePage *p = buffer->pages + i;
        if ((p->flags & 1) && p->used < 8) {
            freePage = i;
            break;
        }
        if (freePage < 0 && !(p->flags & 3))
            freePage = i;
    }
    if (freePage < 0)
        return 0;
    TexturePage *p = buffer->pages + freePage;
    p->flags |= 1;
    *position = (buffer->start + freePage) * 32 + p->used * 4;
    ++p->used;
    return 1;
}

static int reserve(TextureBuffer *buffer, const TextureSize *size, uint32_t layout,
                   uint32_t *position) {
    int span =
        (size->width > 128 ? size->width / 128 : 1) * (size->height > 64 ? size->height / 64 : 1);
    int first = -1;
    for (int i = 0; i < buffer->count; ++i) {
        TexturePage *p = buffer->pages + i;
        if (first < 0 && !(p->flags & 3))
            first = i;
        if (!(p->flags & 2) || p->layout != layout || p->used == UINT32_MAX)
            continue;
        for (int j = 0; j < 32; ++j) {
            unsigned offset = size->order[j];
            uint32_t bits = size->mask >> (offset & 31);
            if (p->used & bits)
                continue;
            if (span > 512 - i)
                return 0;
            *position = (buffer->start + i) * 32 + offset;
            for (int k = 0; k < span; ++k) {
                p[k].used |= bits;
                p[k].flags |= 2;
                p[k].layout = layout;
            }
            return 1;
        }
    }
    if (first < 0 || span > 512 - first)
        return 0;
    *position = (buffer->start + first) * 32;
    for (int k = 0; k < span; ++k)
        buffer->pages[first + k] = (TexturePage){size->mask, 2, layout};
    return 1;
}

int dfs_nextPosition(TextureBuffer *buffer, const TextureSize *sizes, uint32_t base,
                     uint32_t *texture, int palette) {
    if (palette)
        return palettePosition(buffer, texture + 6);
    unsigned shift = !(texture[9] & 1);
    int32_t width = (int32_t)(texture[1] << shift);
    int32_t height = (int32_t)((1u << shift) << (util_PowerOf2(texture[0] >> 16) & 31));
    if (width < 16)
        width = 16;
    if (height < 16)
        height = 16;
    for (int i = 0; i < 28; ++i)
        if (sizes[i].width == width && sizes[i].height == height)
            return reserve(buffer, sizes + i, base + i * sizeof(TextureSize), texture + 4);
    texture[4] = 0;
    return 1;
}
