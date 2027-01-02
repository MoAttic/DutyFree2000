// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_roomlight_native.h"
extern "C" {
#include "g_session.h"
}

namespace {
/** Record offsets, sizes and limits of fx/roomlight.c. */
constexpr int kRoomLightBytes = 28;
constexpr uint32_t kRoomLightColourMask = 0xffffff00u;
constexpr int kRoomLightColourOffset = 20;
constexpr int kRoomLightInitialBytes = 24;
constexpr int kRoomLightIntensityMask = 255;
} // namespace

/** Clears the room light list unless the level restarts. */
void RoomLightUnit::roomlightEnd() {
    if (!word(globals.restart)) {
        slot(globals.roomlights) = 0;
    }
}

/** Reads the initial colour and the current intensity of a room light. */
void RoomLightUnit::roomlightGetRoomColourIntensity() {
    auto initial = word(globals.roomlightinitial);
    if (initial) {
        slot(arg(1)) =
            word(initial + kRoomLightInitialBytes * (arg(0) - 1) + kRoomLightColourOffset) &
            kRoomLightColourMask;
        slot(arg(2)) = memory<RoomLight>(word(globals.roomlights) + kRoomLightBytes * arg(0))->cur &
                       kRoomLightIntensityMask;
    }
    result(initial != 0);
}

/** Sets the mode, speed, phase and colours of a room light. */
void RoomLightUnit::roomlightSet() {
    auto &light = *memory<RoomLight>(word(globals.roomlights) + kRoomLightBytes * arg(0));
    light.mode = arg(1);
    light.speed = ctx->f[kFpArg0];
    light.phase = ctx->f[kFpArg1];
    light.col1 = arg(2);
    light.col2 = arg(kArg3);
}
