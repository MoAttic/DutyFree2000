// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_world.h"
#include "g_util.h"

_Static_assert(sizeof(WorldRoom) == 44 && sizeof(RoomView) == 20, "Unexpected room layout");

int dfs_visible(const RoomView *view) {
    return view->right >= 0 && view->left < 640 && view->left < view->right;
}

int dfs_anyVisible(const RoomView *views, const int32_t *mask, int count) {
    for (int i = 0; i < count; i++)
        if (mask[i] && dfs_visible(views + i))
            return 1;
    return 0;
}

int dfs_roomIntersections(const WorldRoom *rooms, int count, const float *min, const float *max,
                          int32_t *mask) {
    int total = 0;
    for (int i = 0; i < count; i++) {
        int hit = 1;
        for (int j = 0; j < 3; j++)
            if (max[j] < rooms[i].min[j] || rooms[i].max[j] < min[j]) {
                hit = 0;
                break;
            }
        if (mask)
            mask[i] = hit;
        total += hit;
    }
    return total;
}

static float sample(const float *sine, double phase, float freq, int offset) {
    double index = phase * freq * 325.94931f + 0.5;
    int32_t i = index >= -0x1p31 && index < 0x1p31 ? (int32_t)index : INT32_MIN;
    return sine[((uint32_t)i + offset) & 2047];
}

void dfs_wind(float *wind, const float *pos, const float *weather, const float *sine) {
    if (!sine) {
        for (int i = 0; i < 3; i++)
            wind[i] = weather[6 + i];
        return;
    }
    float t = util_ratio(pos[0], weather[12]) + util_ratio(pos[1], weather[13]) +
              util_ratio(pos[2], weather[14]);
    double phase = (weather[15] + t) * 3.141592653589793 * 2.0;
    wind[0] = sample(sine, phase, 0.025f, 0) * 0.6f;
    wind[1] = 0;
    wind[2] = sample(sine, phase, 0.025f, 512) * 0.6f;
    for (int i = 0; i <= 2; i += 2) {
        float a = sample(sine, phase, i ? 0.25f : 0.4f, i * 256);
        float b = sample(sine, phase, i ? 0.35f : 0.3f, i * 256);
        wind[i] *= a > 0 ? a : 0;
        wind[i] *= b > 0 ? b : 0;
    }
}

float dfs_strength(const float *wind, const float *dir) {
    return dir ? wind[0] * dir[0] + wind[1] * dir[1] + wind[2] * dir[2] : wind[2];
}

void dfs_decalStyle(uint32_t type, uint32_t *tex, float *scale, uint32_t *color, int paint,
                    uint64_t *seed, uint32_t *count) {
    uint32_t r = util_newrnd(seed, count);
    *tex = type >= 5 && type <= 18 ? r % 3 + 2 : r % 2;
    *scale = type >= 5 && type <= 7 ? 0.3f : 1.0f;
    if (!paint) {
        *color = 0xffffff;
        return;
    }
    *scale = type >= 8 && type <= 18 ? 2.0f : 1.0f;
    switch (type) {
    case 3:
        *color = 0xff3f00;
        break;
    case 4:
        *color = 0xffff;
        break;
    case 5:
        *color = 0xff;
        break;
    case 6:
        *color = 0xff00;
        break;
    case 7:
        *color = 0xff0000;
        break;
    case 8:
    case 9:
        *color = 0xff003f;
        break;
    case 10:
    case 11:
    case 12:
    case 13:
        *color = 0xff00ff;
        break;
    case 14:
    case 15:
    case 16:
        *color = 0x3fff00;
        break;
    case 17:
    case 18:
        *color = 0xffff00;
        break;
    default:
        *color = 0x3fff;
    }
    *tex = util_newrnd(seed, count) % 2 + 10;
}

void dfs_unlinkBullet(BulletLinks *node, BulletLinks *prev, BulletLinks *next, int32_t *head,
                      int32_t *tail) {
    int32_t a = node->prev, b = node->next;
    if (next) {
        next->prev = a;
        node->prev = -1;
    } else
        *tail = a;
    if (prev) {
        prev->next = b;
        node->next = -1;
    } else
        *head = b;
}

int dfs_rank(int mode, int challenge, int active) {
    if (!active)
        return mode != 7;
    switch (challenge) {
    case 0:
    case 1:
    case 17:
        return 0;
    case 2:
    case 26:
        return 1;
    default:
        return -1; // Read the second character from the guest setup.
    }
}
int dfs_storyPreset(int level) {
    switch (level) {
    case 9:
    case 12:
        return 7;
    case 5:
        return 4;
    case 8:
        return 2;
    default:
        return 12;
    }
}
int dfs_hasCombo(const int32_t *combos, int32_t combo) {
    for (int i = 0; i < 5; i++)
        if (combos[i] == combo)
            return 1;
    return 0;
}
int dfs_mapTune(uint16_t tune, uint16_t lock) {
    if (lock)
        return lock;
    switch (tune) {
    case 0:
        return 3;
    case 1:
        return 2;
    case 2:
        return 1;
    case 3:
        return 5;
    case 4:
        return 4;
    default:
        return 0;
    }
}
