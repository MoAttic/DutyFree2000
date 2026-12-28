// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the room draw of the guest. They read what the view of a player shows and, when the
// host draws the rooms itself, leave the room geometry out of the guest's draw lists. The guest
// records, from the TimeSplitters decompilation: CamPlayer (cam.c), RoomData and roomlightTick
// (bg.c, roomlight.c), and propGfxRoomPreproc (prop.c), which skips the room props while viewbg is
// zero. Every other prop of a room is still drawn.
#include "g_native.h"
#include "g_public.h"
#include <cmath>

namespace {
/** The rooms bgGfx draws lie this many portals deep at most. */
constexpr uint32_t kDrawnDepths = 25;
/** The most rooms a level is read with. The guest draw lists hold 200 rooms for each depth. */
constexpr int32_t kMaxShotRooms = 200;
/** The players with a view of their own. */
constexpr uint32_t kViews = 4;
/** The bytes of a RoomLight record, and the byte of its packed result. */
constexpr uint32_t kRoomLightStride = 28, kRoomLightCur = 24;
/** The shifts of the colour channels of that result, and the value of a full channel. */
constexpr uint32_t kRedShift = 24, kGreenShift = 16, kBlueShift = 8, kChannelMax = 255;
/** The side of a matrix, and the columns that hold the clip depth and the clip w. */
constexpr int kSide = 4, kDepthColumn = 2, kWColumn = 3;
/** The cells of a projection that hold its depth scale and depth offset. */
constexpr int kDepthScale = 10, kDepthOffset = 14;
/** The share that takes a clip depth of -w to w over to 0 to w. */
constexpr float kHalf = 0.5f;

GameRoomHooks g_room_hooks;
/** Whether the host draws the rooms of the views whose draw lists were last built. The camera hook
 *  reads it, so one decision covers both halves of a tick. */
bool g_rooms_taken;

/** The share of each colour channel that the animated light of a room leaves this frame. */
GameRoomLight light_of(uint32_t room, uint32_t packed) {
    const auto share = [packed](uint32_t shift) {
        return static_cast<float>((packed >> shift) & kChannelMax) /
               static_cast<float>(kChannelMax);
    };
    return {room, {share(kRedShift), share(kGreenShift), share(kBlueShift)}};
}

/** Reads the near and far plane out of a guest projection, which maps them to -w and w. False for
 *  a projection that has no such planes. */
bool planes_of(const float *projection, GameRoomShot &shot) {
    const float scale = projection[kDepthScale], offset = projection[kDepthOffset];
    shot.near_plane = offset / (scale - 1.0f);
    shot.far_plane = offset / (scale + 1.0f);
    return std::isfinite(shot.far_plane) && shot.near_plane > 0 &&
           shot.far_plane > shot.near_plane;
}

/** Copies the combined matrix of the guest with its clip depth moved from -w..w to 0..w. */
void native_clip(const float *combined, float (&out)[kGameMatrixCells]) {
    for (int cell = 0; cell < kGameMatrixCells; ++cell) {
        out[cell] = combined[cell];
    }
    for (int row = 0; row < kSide; ++row) {
        float &depth = out[row * kSide + kDepthColumn];
        depth = (depth + out[row * kSide + kWColumn]) * kHalf;
    }
}
} // namespace

void game_set_room_hooks(const GameRoomHooks &hooks) {
    g_room_hooks = hooks;
    g_rooms_taken = false;
}

/** Builds the draw lists without the room props when the host draws the rooms. The setting is put
 *  back right after, so the guest and its debug menu never see it changed. */
void Call::propGfxRoomPreproc() {
    g_rooms_taken = g_room_hooks.takes_rooms && g_room_hooks.takes_rooms();
    if (!g_rooms_taken) {
        runBody();
        return;
    }
    const uint32_t shown = word(globals.viewbg);
    slot(globals.viewbg) = 0;
    runBody();
    slot(globals.viewbg) = shown;
}

/** Fills the camera of the current player into a shot. False while there is none. */
bool Call::shotCamera(GameRoomShot &shot) const {
    const uint32_t player = viewPlayer();
    if (!player) {
        return false;
    }
    const uint32_t projection = word(player + kPlayerProjection);
    const uint32_t combined = word(player + kPlayerCombined);
    shot.player = word(player);
    if (!projection || !combined || shot.player >= kViews) {
        return false;
    }
    native_clip(memory<float>(combined, kGameMatrixCells), shot.view_projection);
    return planes_of(memory<float>(projection, kGameMatrixCells), shot);
}

/** Fills the rooms that bgGfx draws for the player of a shot, and the light of every room. */
void Call::shotRooms(GameRoomShot &shot) {
    const int32_t count = sword(globals.bgNumRooms);
    if (count <= 0 || count > kMaxShotRooms) {
        return;
    }
    const uint32_t lights = word(session().roomlights);
    for (uint32_t room = 1; room <= static_cast<uint32_t>(count); ++room) {
        const ::RoomView *seen = views(shot.player, room, 1);
        if (static_cast<uint32_t>(seen->level) < kDrawnDepths && dfs_visible(seen)) {
            shot.rooms.push_back(room);
        }
        if (lights) {
            shot.lights.push_back(
                light_of(room, word(lights + kRoomLightStride * room + kRoomLightCur)));
        }
    }
}

/** Tells the host what this view shows, then lets the guest draw what it still draws. */
void Call::bgGfx() {
    GameRoomShot shot;
    if (g_rooms_taken && g_room_hooks.view && shotCamera(shot)) {
        shot.level = word(globals.level);
        shotRooms(shot);
        g_room_hooks.view(shot);
    }
    runBody();
}
