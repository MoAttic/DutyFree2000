// SPDX-License-Identifier: GPL-3.0-or-later
// The volume of a sound in the world. MoTech places it for the nearest player, and the game keeps
// its own volume range, pan law and option volume.
#include "g_native.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

extern "C" {
#include <motech/audio_spatial.h>
}

namespace {
/** Offsets in a sound table entry and in a player record, the same in all three versions. */
constexpr uint32_t kEntryRangeScaleOffset = 20;
constexpr uint32_t kPlayerRecordBytes = 1820;
constexpr uint32_t kPlayerEyeOffset = 0x98;
constexpr uint32_t kPlayerViewOffset = 0x6e4;
/** The loudest level of a sound and the parts of the volume percentage and the option volume. */
constexpr int32_t kLoudest = 8191;
constexpr float kPercent = 100.0f;
constexpr int kVolumeShift = 4;
/** The floats of one row of a view matrix. */
constexpr size_t kRowFloats = 4;

/** A listener at a place that looks along -z with y up, so its right is +x. */
MoTechSpatialListener level_listener(MoTechVec3 at) {
    return {.position = at, .forward = {0.0f, 0.0f, -1.0f}, .up = {0.0f, 1.0f, 0.0f}};
}

/** Places a point of the world for the nearest listener. The game gave a sound that MoTech cannot
 *  place, such as one with no fade distance, so it fails fast. */
MoTechSpatialPlacement place(const MoTechSpatialListener *listeners, size_t count,
                             const MoTechSpatialEmitter &emitter) {
    const MoTechSpatialScene scene{.listeners = listeners, .count = count, .hooks = nullptr};
    MoTechSpatialPlacement placed{};
    if (const int status = motech_spatial_place(&scene, &emitter, &placed); status != MOTECH_OK) {
        std::fprintf(stderr, "sound: MoTech cannot place a sound, status %d\n", status);
        std::abort();
    }
    return placed;
}
} // namespace

/** soundCalcVol(entry, pos, left, right, dist, range): the stereo volume of a sound. */
void Call::soundCalcVol() {
    const uint32_t entry = arg(0), pos = arg(1), left = arg(2), right = arg(3);
    const float distance = ctx->f[kFpArg0];
    int32_t range = sarg(kArg4);
    const float scale =
        static_cast<float>(*memory<uint16_t>(entry + kEntryRangeScaleOffset)) / kPercent;
    const float headroom = scale * static_cast<float>(kLoudest - range);
    MoTechVec3 source{};
    size_t players = 0;
    if (pos) {
        players = word(globals.local_count);
        if (players == 0) {
            return;
        }
        if (players > MOTECH_SPATIAL_MAX_SEATS) {
            std::abort();
        }
        source = *memory<MoTechVec3>(pos);
        std::array<MoTechSpatialListener, MOTECH_SPATIAL_MAX_SEATS> ears{};
        const uint32_t records = word(globals.players);
        for (uint32_t i = 0; i < players; ++i) {
            ears[i] = level_listener(
                *memory<MoTechVec3>(records + i * kPlayerRecordBytes + kPlayerEyeOffset));
        }
        const MoTechSpatialPlacement near = place(ears.data(), players,
                                                  {.position = source,
                                                   .radius = 0.0f,
                                                   .gain = 1.0f,
                                                   .curve = MOTECH_SPATIAL_CURVE_LINEAR,
                                                   .distance = distance,
                                                   .power = 0.0f,
                                                   .floor = 0.0f});
        range += static_cast<int32_t>(headroom * near.attenuation);
    } else {
        range += static_cast<int32_t>(headroom);
    }
    int32_t near_side = range, far_side = range;
    const uint32_t view =
        players == 1 ? word(word(globals.env.currentplayer) + kPlayerViewOffset) : uint32_t{0};
    float pan = 0.0f;
    if (view) {
        const float *const m = memory<float>(view, 3 * kRowFloats);
        const MoTechVec3 eye = *memory<MoTechVec3>(word(globals.players) + kPlayerEyeOffset);
        const float x = source.x - eye.x, y = source.y - eye.y, z = source.z - eye.z;
        const MoTechSpatialListener head = level_listener({0.0f, 0.0f, 0.0f});
        const MoTechSpatialPlacement seen =
            place(&head, 1,
                  {.position = {m[0] * x + m[4] * y + m[8] * z, m[1] * x + m[5] * y + m[9] * z,
                                m[2] * x + m[6] * y + m[10] * z},
                   .radius = 0.0f,
                   .gain = 1.0f,
                   .curve = MOTECH_SPATIAL_CURVE_NONE,
                   .distance = 0.0f,
                   .power = 0.0f,
                   .floor = 0.0f});
        pan = std::sin(seen.azimuth);
        far_side =
            pan > 0.0f
                ? static_cast<int32_t>(static_cast<float>(range) * (1.0f - pan))
                : static_cast<int32_t>(pan * static_cast<float>(range) + static_cast<float>(range));
    }
    const int32_t volume = sword(globals.soundVolume);
    *memory<int32_t>(left) = ((pan > 0.0f ? far_side : near_side) * volume) >> kVolumeShift;
    *memory<int32_t>(right) = ((pan > 0.0f ? near_side : far_side) * volume) >> kVolumeShift;
}
