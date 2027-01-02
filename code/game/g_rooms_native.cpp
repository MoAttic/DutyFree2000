// SPDX-License-Identifier: GPL-3.0-or-later
// The room draw of the host inside the one of the guest. It reads what the view of a player shows
// and, when the host draws the rooms itself, leaves the room geometry out of the guest's draw
// lists. The guest records, from the TimeSplitters decompilation: CamPlayer (cam.c), RoomData and
// roomlightTick (bg.c, roomlight.c), propGfxRoomPreproc (prop.c), which starts the draw lists of a
// tick, and propGfxRoom, which bgGfx calls once for each pass of each room it draws. The room
// itself is a prop of that room. partGfx (ob.c) does more with it than draw: it sets the brightness
// byte of every lamp of a part, which lights the weapon, the characters and the casings near it,
// and it draws the glow of the lamp. So the guest still draws the room prop, with the geometry of
// its parts hidden. The host's rooms go into the draw list of the guest as packets, which the draw
// list unit appends (kick_native_draw).
#include "g_rooms.h"
extern "C" {
#include "g_session.h"
}
#include "g_bg_native.h"
#include "g_cam_native.h"
#include "g_dl_native.h"
#include "g_memdb_native.h"
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace {
/** The rooms bgGfx draws lie this many portals deep at most. */
constexpr uint32_t kDrawnDepths = 25;
/** The most rooms a level is read with. The guest draw lists hold 200 rooms for each depth. */
constexpr int32_t kMaxShotRooms = 200;
/** The prop lists that hold the weapon of each player start here (gunGfx of gun.c). */
constexpr uint32_t kWeaponRoom = 201;
/** Where a prop keeps its object. The object starts with its model, and the model with the count of
 *  its parts, which lie before it (Prop, ObInst and ObModel of the decompilation). */
constexpr uint32_t kPropObject = 32;
/** The bytes of a part, and where it keeps the geometry of its opaque and its translucent pass. */
constexpr uint32_t kPartBytes = 80, kOpaqueOffset = 8, kTranslucentOffset = 12;
constexpr std::array<uint32_t, 2> kPartGeometry{kOpaqueOffset, kTranslucentOffset};
/** The most parts of a room. The level export refuses a room of more. */
constexpr uint32_t kMaxRoomParts = 1024;
/** A chunk record of a geometry list, and where it keeps its format. A negative format ends the
 *  list, and format 2 is environment mapped. */
constexpr uint32_t kChunkBytes = 24, kChunkFormat = 20, kReflectiveFormat = 2;
/** The most chunks of one list. */
constexpr uint32_t kMaxChunks = 4096;
/** The draw list takes its memory in whole quadwords. */
constexpr uint32_t kQuadBytes = 16;
/** The players with a view of their own. */
constexpr uint32_t kViews = 4;
/** The shifts of the colour channels of a packed room light, and the value of a full channel. */
constexpr uint32_t kRedShift = 24, kGreenShift = 16, kBlueShift = 8, kChannelMax = 255;
/** The bits of a byte, and what vtxlistcolour divides a channel by. */
constexpr uint32_t kByteBits = 8;
constexpr float kTintUnit = 256.0f;
/** The side of a matrix, and the columns that hold the clip depth and the clip w. */
constexpr int kSide = 4, kDepthColumn = 2, kWColumn = 3;
/** The cells of a projection that hold its depth scale and depth offset. */
constexpr int kDepthScale = 10, kDepthOffset = 14;
/** The share that takes a clip depth of -w to w over to 0 to w. */
constexpr float kHalf = 0.5f;

/** The room draw as it stands between the guest functions that take part in it. */
struct RoomDraw {
    GameRoomHooks hooks;
    /** Whether the view bgGfx draws was heard by the host, so that its rooms can be named. */
    bool view_heard = false;
    /** Whether the host draws the rooms of the views whose draw lists were last built. The camera
     *  hook reads it, so one decision covers both halves of a tick. */
    bool rooms_taken = false;
    /** The mark of the world of the view being drawn, zero outside of it. */
    uint64_t world = 0;
};
RoomDraw g_draw;

/** The share of each colour channel that the animated light of a room leaves this frame. The guest
 *  tints the painted colours byte by byte in memory order (vtxlistcolour of roomlight.c), so there
 *  the low byte is red. It leaves the colours alone under a light of all ones. */
GameRoomLight light_of(uint32_t room, uint32_t packed) {
    const auto share = [packed](uint32_t shift) {
        return static_cast<float>((packed >> shift) & kChannelMax) /
               static_cast<float>(kChannelMax);
    };
    GameRoomLight light{room, {share(kRedShift), share(kGreenShift), share(kBlueShift)}};
    for (uint32_t channel = 0; packed != UINT32_MAX && channel < std::size(light.painted);
         ++channel) {
        light.painted[channel] =
            static_cast<float>((packed >> (channel * kByteBits)) & kChannelMax) / kTintUnit;
    }
    return light;
}

/** Reads the near and far plane out of a guest projection, which maps them to -w and w. False for
 *  a projection that has no such planes. */
bool planes_of(const float *projection, GameRoomShot &shot) {
    const float scale = projection[kDepthScale], offset = projection[kDepthOffset];
    shot.near_plane = offset / (scale - 1.0f);
    shot.far_plane = offset / (scale + 1.0f);
    return std::isfinite(shot.far_plane) && shot.near_plane > 0 && shot.far_plane > shot.near_plane;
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

/** The model of the prop of a room, zero for none. Its parts lie before it. */
uint32_t model_of(const GuestCall &call, uint32_t room) {
    const uint32_t prop = call.word(call.word(call.globals.roomprops) + room * kWordBytes);
    const uint32_t object = prop ? call.word(prop + kPropObject) : 0;
    const uint32_t model = object ? call.word(object) : 0;
    if (model && call.word(model) > kMaxRoomParts) {
        throw std::runtime_error("The guest holds a room of too many parts");
    }
    return model;
}

/** The list the guest still draws of a geometry list: its environment mapped chunks, whose texture
 *  coordinates the game works out from the view. Zero when it has none. A list that also holds
 *  other chunks is copied without them into the memory of the draw list. */
uint32_t reflective(GuestCall &call, uint32_t list) {
    std::vector<uint32_t> kept;
    uint32_t count = 0;
    for (; list && call.sword(list + count * kChunkBytes + kChunkFormat) >= 0; ++count) {
        if (count == kMaxChunks) {
            throw std::runtime_error("The guest holds a geometry list without an end");
        }
        if (call.word(list + count * kChunkBytes + kChunkFormat) == kReflectiveFormat) {
            kept.push_back(list + count * kChunkBytes);
        }
    }
    if (kept.empty()) {
        return 0;
    }
    if (kept.size() == count) {
        return list;
    }
    const auto records = static_cast<uint32_t>(kept.size());
    const uint32_t bytes = ((records + 1) * kChunkBytes + kQuadBytes - 1) / kQuadBytes * kQuadBytes;
    const uint32_t copy = take_draw_memory(call, bytes);
    uint8_t *out = call.memory<uint8_t>(copy, bytes);
    std::memset(out, 0, bytes);
    for (const uint32_t record : kept) {
        std::memcpy(out, call.memory<uint8_t>(record, kChunkBytes), kChunkBytes);
        out += kChunkBytes;
    }
    call.slot(copy + records * kChunkBytes + kChunkFormat) = UINT32_MAX;
    return copy;
}

/** Lets the guest draw a room with the geometry of its own prop hidden, but for what is environment
 *  mapped. A part without geometry draws nothing, and the guest still lights its lamps. The
 *  geometry is put back right after, so nothing else of the guest ever sees it gone. */
void draw_bare(GuestCall &call, uint32_t room) {
    const uint32_t model = model_of(call, room);
    const uint32_t parts = model ? call.word(model) : 0;
    std::vector<std::array<uint32_t, kPartGeometry.size()>> held(parts);
    for (uint32_t i = 0; i < parts; ++i) {
        const uint32_t part = model - (i + 1) * kPartBytes;
        for (size_t pass = 0; pass < kPartGeometry.size(); ++pass) {
            held[i][pass] = call.word(part + kPartGeometry[pass]);
            call.slot(part + kPartGeometry[pass]) = reflective(call, held[i][pass]);
        }
    }
    call.runBody();
    for (uint32_t i = 0; i < parts; ++i) {
        const uint32_t part = model - (i + 1) * kPartBytes;
        for (size_t pass = 0; pass < kPartGeometry.size(); ++pass) {
            call.slot(part + kPartGeometry[pass]) = held[i][pass];
        }
    }
}

/** Fills the rooms that bgGfx draws for the player of a shot, and the light of every room. */
void fill_rooms(const GuestCall &call, GameRoomShot &shot) {
    const int32_t count = call.sword(call.globals.bgNumRooms);
    if (count <= 0 || count > kMaxShotRooms) {
        return;
    }
    const uint32_t rooms = static_cast<uint32_t>(count) + 1;
    const uint32_t lights = call.word(call.globals.roomlights);
    const RoomLight *light = lights ? call.memory<RoomLight>(lights, rooms) : nullptr;
    const RoomView *seen = room_views(call, shot.player, 0, rooms);
    for (uint32_t room = 1; room < rooms; ++room) {
        if (static_cast<uint32_t>(seen[room].level) < kDrawnDepths && dfs_visible(seen + room)) {
            shot.rooms.push_back(room);
        }
        if (light) {
            shot.lights.push_back(light_of(room, light[room].cur));
        }
    }
}

/** Puts a mark into the draw list, or nothing for zero. */
void put_mark(GuestCall &call, uint64_t id) {
    if (id) {
        kick_native_draw(call, id);
    }
}
} // namespace

void game_set_room_hooks(const GameRoomHooks &hooks) {
    g_draw.hooks = hooks;
    g_draw.rooms_taken = false;
    g_draw.world = 0;
}

bool shot_camera(const GuestCall &call, GameRoomShot &shot) {
    const uint32_t player = camera_player(call);
    if (!player) {
        return false;
    }
    const uint32_t projection = call.word(player + kPlayerProjection);
    const uint32_t combined = call.word(player + kPlayerCombined);
    shot.player = call.word(player);
    if (!projection || !combined || shot.player >= kViews) {
        return false;
    }
    native_clip(call.memory<float>(combined, kGameMatrixCells), shot.view_projection);
    return planes_of(call.memory<float>(projection, kGameMatrixCells), shot);
}

void rooms_begin_tick() {
    g_draw.rooms_taken = g_draw.hooks.takes_rooms && g_draw.hooks.takes_rooms();
}

void rooms_begin_view(GuestCall &call) {
    GameRoomShot shot;
    const bool hears_rooms = g_draw.rooms_taken && g_draw.hooks.view;
    const bool asked = hears_rooms || g_draw.hooks.world;
    const bool seen = asked && shot_camera(call, shot);
    g_draw.world = seen && g_draw.hooks.world ? g_draw.hooks.world(shot) : 0;
    put_mark(call, g_draw.world);
    if (seen && hears_rooms) {
        shot.level = call.word(call.globals.level);
        fill_rooms(call, shot);
        g_draw.hooks.view(shot);
        g_draw.view_heard = true;
    }
}

void rooms_end_view() {
    g_draw.view_heard = false;
}

void rooms_end_world(GuestCall &call) {
    if (g_draw.world && g_draw.hooks.still) {
        put_mark(call, g_draw.hooks.still());
    }
    g_draw.world = 0;
}

// The weapon of a player moves with the view, so it stands still.
void rooms_draw(GuestCall &call) {
    const uint32_t room = call.arg(0);
    if (g_draw.world && g_draw.hooks.still && room - kWeaponRoom < kViews) {
        put_mark(call, g_draw.hooks.still());
        call.runBody();
        put_mark(call, g_draw.world);
        return;
    }
    const bool level_room = room >= 1 && call.sword(call.globals.bgNumRooms) >= call.sarg(0);
    if (g_draw.view_heard && g_draw.hooks.room && level_room) {
        put_mark(call, g_draw.hooks.room(room, call.arg(1)));
    }
    if (g_draw.rooms_taken && level_room) {
        draw_bare(call, room);
        return;
    }
    call.runBody();
}
