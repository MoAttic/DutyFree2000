// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_world.h"
#include "g_util.h"
#include <stddef.h>

/** The guest byte sizes of a room and of a room view, and the width of the screen in pixels. */
enum { kWorldRoomBytes = 44, kRoomViewBytes = 20, kScreenWidth = 640 };

/** The positions in the weather record: the wind, the wind scales and the wind phase. */
enum {
    kWeatherWind = 6,
    kWeatherScaleX = 12,
    kWeatherScaleY = 13,
    kWeatherScaleZ = 14,
    kWeatherPhase = 15
};

/** The size of the sine table, as the mask of an index and the step of a gust offset. */
enum { kSineMask = 2047, kSineQuarter = 512, kSineOffsetStep = 256 };

/** The decal types that pick a splash texture, a small scale or a large scale, and the sizes the
 * textures cycle through. */
enum {
    kDecalSplashFirst = 5,
    kDecalSplashLast = 18,
    kDecalSmallLast = 7,
    kDecalLargeFirst = 8,
    kDecalSplashTextures = 3,
    kDecalSplashTextureBase = 2,
    kDecalPaintTextureBase = 10
};

/** The challenges that rank like the first two challenges, and like the third, and the mode that
 * ranks first when nothing is active. */
enum { kChallengeRankLow = 17, kChallengeRankHigh = 26, kUnrankedMode = 7 };

/** The number of combo slots, and the preset a level gets when it has none of its own. */
enum { kComboSlots = 5, kStoryPresetDefault = 12 };

/** The scale from the wind phase to a sine table index. */
static const float kPhaseToIndex = 325.94931f;

/** The range of a signed 32 bit word, two to the thirty first power. */
static const double kInt32Limit = 0x1p31;

/** Pi, the wind frequency of the first sine and the wind strength. */
static const double kPi = 3.141592653589793;
static const float kWindFrequency = 0.025f;
static const float kWindStrength = 0.6f;

/** The frequencies of the two gust sines of each horizontal axis. */
static const float kGustFrequencyX1 = 0.4f;
static const float kGustFrequencyX2 = 0.3f;
static const float kGustFrequencyZ1 = 0.25f;
static const float kGustFrequencyZ2 = 0.35f;

/** The scales of a small and a large decal. */
static const float kDecalSmallScale = 0.3f;
static const float kDecalLargeScale = 2.0f;

/** The decal color when nothing is painted, and when the type has none of its own. */
static const uint32_t kDecalPlain = 0xffffff;
static const uint32_t kDecalFallback = 0x3fff;

/** The paint color of each decal type from zero up. */
static const uint32_t kDecalColors[] = {
    0x3fff,   0x3fff,   0x3fff,   0xff3f00, 0xffff,   0xff,     0xff00,
    0xff0000, 0xff003f, 0xff003f, 0xff00ff, 0xff00ff, 0xff00ff, 0xff00ff,
    0x3fff00, 0x3fff00, 0x3fff00, 0xffff00, 0xffff00,
};

/** A story level and the preset it gets. */
typedef struct {
    int level, preset;
} StoryPreset;

/** The preset of the levels that have their own. */
static const StoryPreset kStoryPresets[] = {{9, 7}, {12, 7}, {5, 4}, {8, 2}};

/** The tune that each of the first five tunes maps to. */
static const int kTuneMap[] = {3, 2, 1, 5, 4};

_Static_assert(sizeof(WorldRoom) == kWorldRoomBytes && sizeof(RoomView) == kRoomViewBytes,
               "Unexpected room layout");

/** Tells whether a room view lies on screen. */
int dfs_visible(const RoomView *view) {
    return view->right >= 0 && view->left < kScreenWidth && view->left < view->right;
}

/** Tells whether any masked room view lies on screen. */
int dfs_anyVisible(const RoomView *views, const int32_t *mask, int count) {
    for (int i = 0; i < count; i++) {
        if (mask[i] && dfs_visible(views + i)) {
            return 1;
        }
    }
    return 0;
}

/** Counts the rooms that a box overlaps and marks them in the mask. */
int dfs_roomIntersections(const WorldRoom *rooms, int count, const float *min, const float *max,
                          int32_t *mask) {
    int total = 0;
    for (int i = 0; i < count; i++) {
        int hit = 1;
        for (int j = 0; j < MathVectorSize; j++) {
            if (max[j] < rooms[i].min[j] || rooms[i].max[j] < min[j]) {
                hit = 0;
                break;
            }
        }
        if (mask) {
            mask[i] = hit;
        }
        total += hit;
    }
    return total;
}

/** Reads the sine table at a phase and frequency, moved by an offset. */
static float sample(const float *sine, double phase, float freq, int offset) {
    double index = phase * (double)freq * (double)kPhaseToIndex + 0.5;
    int32_t i = index >= -kInt32Limit && index < kInt32Limit ? (int32_t)index : INT32_MIN;
    return sine[((uint32_t)i + (uint32_t)offset) & kSineMask];
}

/** Computes the wind at a position from the weather and the sine table. */
void dfs_wind(float *wind, const float *pos, const float *weather, const float *sine) {
    if (!sine) {
        for (int i = 0; i < MathVectorSize; i++) {
            wind[i] = weather[kWeatherWind + i];
        }
        return;
    }
    float t = util_ratio(pos[0], weather[kWeatherScaleX]) +
              util_ratio(pos[1], weather[kWeatherScaleY]) +
              util_ratio(pos[2], weather[kWeatherScaleZ]);
    double phase = (double)(weather[kWeatherPhase] + t) * kPi * 2.0;
    wind[0] = sample(sine, phase, kWindFrequency, 0) * kWindStrength;
    wind[1] = 0;
    wind[2] = sample(sine, phase, kWindFrequency, kSineQuarter) * kWindStrength;
    for (int i = 0; i <= 2; i += 2) {
        float a = sample(sine, phase, i ? kGustFrequencyZ1 : kGustFrequencyX1, i * kSineOffsetStep);
        float b = sample(sine, phase, i ? kGustFrequencyZ2 : kGustFrequencyX2, i * kSineOffsetStep);
        wind[i] *= a > 0 ? a : 0;
        wind[i] *= b > 0 ? b : 0;
    }
}

/** Gives the wind strength along a direction, or along the Z axis without one. */
float dfs_strength(const float *wind, const float *dir) {
    return dir ? wind[0] * dir[0] + wind[1] * dir[1] + wind[2] * dir[2] : wind[2];
}

/** Gives the texture of a decal type from a random draw. */
static uint32_t decalTexture(uint32_t type, uint32_t draw) {
    return type >= kDecalSplashFirst && type <= kDecalSplashLast
               ? draw % kDecalSplashTextures + kDecalSplashTextureBase
               : draw % 2;
}

/** Gives the scale of a decal type, with the larger one for painted decals of the large types. */
static float decalScale(uint32_t type, int paint) {
    if (paint) {
        return type >= kDecalLargeFirst && type <= kDecalSplashLast ? kDecalLargeScale : 1.0f;
    }
    return type >= kDecalSplashFirst && type <= kDecalSmallLast ? kDecalSmallScale : 1.0f;
}

/** Gives the paint color of a decal type. */
static uint32_t decalColor(uint32_t type) {
    return type < sizeof kDecalColors / sizeof kDecalColors[0] ? kDecalColors[type]
                                                               : kDecalFallback;
}

/** Chooses the texture, scale and color of a bullet decal, drawing from the guest generator. */
void dfs_decalStyle(uint32_t type, int paint, const DecalOutput *out, const DecalRandom *random) {
    uint32_t r = util_newrnd(random->seed, random->count);
    *out->tex = decalTexture(type, r);
    *out->scale = decalScale(type, 0);
    if (!paint) {
        *out->color = kDecalPlain;
        return;
    }
    *out->scale = decalScale(type, paint);
    *out->color = decalColor(type);
    *out->tex = util_newrnd(random->seed, random->count) % 2 + kDecalPaintTextureBase;
}

/** Removes a bullet from its list and joins its neighbors. */
void dfs_unlinkBullet(BulletLinks *node, BulletLinks *prev, BulletLinks *next, int32_t *head,
                      int32_t *tail) {
    int32_t a = node->prev, b = node->next;
    if (next) {
        next->prev = a;
        node->prev = -1;
    } else {
        *tail = a;
    }
    if (prev) {
        prev->next = b;
        node->next = -1;
    } else {
        *head = b;
    }
}

/** Gives the rank rule of a challenge, or -1 when the guest setup decides. */
int dfs_rank(int mode, int challenge, int active) {
    if (!active) {
        return mode != kUnrankedMode;
    }
    if (challenge == 0 || challenge == 1 || challenge == kChallengeRankLow) {
        return 0;
    }
    if (challenge == 2 || challenge == kChallengeRankHigh) {
        return 1;
    }
    return -1; // Read the second character from the guest setup.
}
/** Gives the preset of a story level. */
int dfs_storyPreset(int level) {
    for (size_t i = 0; i < sizeof kStoryPresets / sizeof kStoryPresets[0]; i++) {
        if (kStoryPresets[i].level == level) {
            return kStoryPresets[i].preset;
        }
    }
    return kStoryPresetDefault;
}
/** Tells whether a combo is among the combo slots. */
int dfs_hasCombo(const int32_t *combos, int32_t combo) {
    for (int i = 0; i < kComboSlots; i++) {
        if (combos[i] == combo) {
            return 1;
        }
    }
    return 0;
}
/** Gives the mapped tune, or the lock when one is set. */
int dfs_mapTune(uint16_t tune, uint16_t lock) {
    if (lock) {
        return lock;
    }
    return tune < sizeof kTuneMap / sizeof kTuneMap[0] ? kTuneMap[tune] : 0;
}
