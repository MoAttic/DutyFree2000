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
/** The rows of a view matrix that turn a direction, for the x, y and z of the world. */
constexpr uint32_t kTurnRows = 3;

/** One row of a guest view matrix. */
struct ViewRow {
    MoTechVec3 to;
    float w;
};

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

/** The share of its headroom that a sound keeps for the nearest of the players, 1 at an eye and 0
 *  from the fade distance on. */
float nearest_fade(const Call &call, const MoTechVec3 &source, uint32_t players, float distance) {
    if (players > MOTECH_SPATIAL_MAX_SEATS) {
        std::abort();
    }
    std::array<MoTechSpatialListener, MOTECH_SPATIAL_MAX_SEATS> ears{};
    const uint32_t records = call.word(call.globals.players);
    for (uint32_t i = 0; i < players; ++i) {
        ears[i] = level_listener(
            *call.memory<MoTechVec3>(records + i * kPlayerRecordBytes + kPlayerEyeOffset));
    }
    return place(ears.data(), players,
                 {.position = source,
                  .radius = 0.0f,
                  .gain = 1.0f,
                  .curve = MOTECH_SPATIAL_CURVE_LINEAR,
                  .distance = distance,
                  .power = 0.0f,
                  .floor = 0.0f})
        .attenuation;
}

/** The sine of the azimuth of a sound in the view of the one player, positive to the right. */
float view_pan(const Call &call, const MoTechVec3 &source, uint32_t view) {
    const ViewRow *const row = call.memory<ViewRow>(view, kTurnRows);
    const MoTechVec3 eye =
        *call.memory<MoTechVec3>(call.word(call.globals.players) + kPlayerEyeOffset);
    const float x = source.x - eye.x, y = source.y - eye.y, z = source.z - eye.z;
    const MoTechVec3 seen = {row[0].to.x * x + row[1].to.x * y + row[2].to.x * z,
                             row[0].to.y * x + row[1].to.y * y + row[2].to.y * z,
                             row[0].to.z * x + row[1].to.z * y + row[2].to.z * z};
    const MoTechSpatialListener head = level_listener({0.0f, 0.0f, 0.0f});
    return std::sin(place(&head, 1,
                          {.position = seen,
                           .radius = 0.0f,
                           .gain = 1.0f,
                           .curve = MOTECH_SPATIAL_CURVE_NONE,
                           .distance = 0.0f,
                           .power = 0.0f,
                           .floor = 0.0f})
                        .azimuth);
}
} // namespace

/** soundCalcVol(entry, pos, left, right, dist, range): the stereo volume of a sound. */
void Call::soundCalcVol() {
    const uint32_t entry = arg(0), pos = arg(1), left = arg(2), right = arg(kArg3);
    int32_t range = sarg(kArg4);
    const float scale =
        static_cast<float>(*memory<uint16_t>(entry + kEntryRangeScaleOffset)) / kPercent;
    const float headroom = scale * static_cast<float>(kLoudest - range);
    const uint32_t players = pos ? word(globals.local_count) : 0;
    if (pos && players == 0) {
        return;
    }
    const MoTechVec3 source = pos ? *memory<MoTechVec3>(pos) : MoTechVec3{};
    const float fade = pos ? nearest_fade(*this, source, players, ctx->f[kFpArg0]) : 1.0f;
    range += static_cast<int32_t>(headroom * fade);
    const uint32_t view =
        players == 1 ? word(word(globals.env.currentplayer) + kPlayerViewOffset) : uint32_t{0};
    const float pan = view ? view_pan(*this, source, view) : 0.0f;
    // The pan takes the far side down and leaves the near one at the whole range.
    const auto whole = static_cast<float>(range);
    const int32_t left_level = pan > 0.0f ? static_cast<int32_t>(whole * (1.0f - pan)) : range;
    const int32_t right_level = pan < 0.0f ? static_cast<int32_t>(pan * whole + whole) : range;
    const int32_t volume = sword(globals.soundVolume);
    *memory<int32_t>(left) = (left_level * volume) >> kVolumeShift;
    *memory<int32_t>(right) = (right_level * volume) >> kVolumeShift;
}
