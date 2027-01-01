// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the room draw of the guest. They read what the view of a player shows and, when the
// host draws the rooms itself, leave the room geometry out of the guest's draw lists. The guest
// records, from the TimeSplitters decompilation: CamPlayer (cam.c), RoomData and roomlightTick
// (bg.c, roomlight.c), propGfxRoomPreproc (prop.c), which starts the draw lists of a tick, and
// propGfxRoom, which bgGfx calls once for each pass of each room it draws. The room itself is a
// prop of that room. partGfx (ob.c) does more with it than draw: it sets the brightness byte of
// every lamp of a part, which lights the weapon, the characters and the casings near it, and it
// draws the glow of the lamp. So the guest still draws the room prop, with the geometry of its
// parts hidden. The host's rooms go into the draw list of the guest as packets of the shape dlLabel
// (dl.c) appends: a DMA ref tag at gfxtag to a VIF unpack of one A+D write, which the VU1 kicks to
// the GS.
#include "g_native.h"
#include "g_public.h"
#include <array>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>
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
/** Where a part keeps the record of the streams of its opaque pass, and the bytes of a record. Its
 *  first word is the address of the strips. */
constexpr uint32_t kPartStreams = 20, kStreamsBytes = 24;
/** The most parts of a room. The level export refuses a room of more. */
constexpr uint32_t kMaxRoomParts = 1024;
/** A chunk record of a geometry list, and where it keeps its format. A negative format ends the
 *  list, and format 2 is environment mapped. */
constexpr uint32_t kChunkBytes = 24, kChunkFormat = 20, kReflectiveFormat = 2;
/** Where a chunk keeps its first strip and the count of them. */
constexpr uint32_t kChunkFirstStrip = 4, kChunkStrips = 8;
/** A strip starts with the GIF tag that the VU1 kicks. Its first word marks the last strip, and its
 *  second word holds the fog bit of PRIM. */
constexpr uint32_t kStripBytes = 16, kStripEnd = 0x8000, kStripFog = 0x00100000;
/** The most strips of a chunk. The level export refuses a chunk of more. */
constexpr uint32_t kMaxStrips = 4096;
/** The most chunks of one list. */
constexpr uint32_t kMaxChunks = 4096;
/** The draw list takes its memory in whole quadwords. */
constexpr uint32_t kQuadBytes = 16;
/** The players with a view of their own. */
constexpr uint32_t kViews = 4;
/** The bytes of a RoomLight record, and the byte of its packed result. */
constexpr uint32_t kRoomLightStride = 28, kRoomLightCur = 24;
/** The shifts of the colour channels of that result, and the value of a full channel. */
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

/** The bytes of a packet, and of a DMA tag. A ref tag holds its quadword count and its kind. */
constexpr uint32_t kPacketBytes = 48, kDmaTagBytes = 16, kRefTag = 0x30;
constexpr uint32_t kTagKindByte = 3, kTagAddress = 4;
/** The words of a packet: the VIF unpack of two quadwords, a GIF tag of one A+D write with end of
 *  packet, the write of R_NATIVE_DRAW, and the VU1 kick that sends it. */
constexpr uint32_t kUnpackTwo = 0x6c028000, kGifLoopOnce = 0x8001, kGifOneRegister = 0x10000000,
                   kGifAd = 0xE, kNativeDrawRegister = 0x7e, kKick = 0x140007fc,
                   kFlush = 0x11000000;
constexpr uint32_t kWordBits = 32;

GameRoomHooks g_room_hooks;
/** Whether the view bgGfx draws was heard by the host, so that its rooms can be named. */
bool g_view_heard;
/** Whether the host draws the rooms of the views whose draw lists were last built. The camera hook
 *  reads it, so one decision covers both halves of a tick. */
bool g_rooms_taken;
/** The level whose strips were last read for fog: its number, its room table and its rooms. */
struct FogSeen {
    uint32_t level = 0, table = 0, count = 0;
    bool fogged = false;
};
std::optional<FogSeen> g_fog_seen;
/** The mark of the world of the view being drawn, zero outside of it. */
uint64_t g_world;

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
} // namespace

void game_set_room_hooks(const GameRoomHooks &hooks) {
    g_room_hooks = hooks;
    g_rooms_taken = false;
    g_fog_seen.reset();
    g_world = 0;
}

/** The model of the prop of a room, zero for none. Its parts lie before it. */
uint32_t Call::roomModel(uint32_t room) {
    const uint32_t prop = word(word(globals.roomprops) + room * kWordBytes);
    const uint32_t object = prop ? word(prop + kPropObject) : 0;
    const uint32_t model = object ? word(object) : 0;
    if (model && word(model) > kMaxRoomParts) {
        throw std::runtime_error("The guest holds a room of too many parts");
    }
    return model;
}

/** Says whether a strip of a chunk turns fog on. */
bool Call::chunkFogged(uint32_t chunk, uint32_t packets) {
    const uint32_t strips = word(chunk + kChunkStrips);
    if (strips > kMaxStrips) {
        throw std::runtime_error("The guest holds a chunk of too many strips");
    }
    const uint32_t first = packets + word(chunk + kChunkFirstStrip) * kStripBytes;
    for (uint32_t strip = 0; strip < strips; ++strip) {
        const uint32_t tag = first + strip * kStripBytes;
        if (word(tag + kWordBytes) & kStripFog) {
            return true;
        }
        if (word(tag) & kStripEnd) {
            break;
        }
    }
    return false;
}

/** Says whether a geometry list turns fog on. An environment mapped chunk does not count, since the
 *  guest draws it in any case. */
bool Call::listFogged(uint32_t list, uint32_t packets) {
    for (uint32_t i = 0; list && sword(list + i * kChunkBytes + kChunkFormat) >= 0; ++i) {
        if (i == kMaxChunks) {
            throw std::runtime_error("The guest holds a geometry list without an end");
        }
        const uint32_t chunk = list + i * kChunkBytes;
        if (word(chunk + kChunkFormat) != kReflectiveFormat && chunkFogged(chunk, packets)) {
            return true;
        }
    }
    return false;
}

/** Says whether a surface of a room turns fog on. */
bool Call::roomFogged(uint32_t room) {
    const uint32_t model = roomModel(room);
    const uint32_t parts = model ? word(model) : 0;
    for (uint32_t i = 0; i < parts; ++i) {
        const uint32_t part = model - (i + 1) * kPartBytes;
        for (uint32_t pass = 0; pass < kPartGeometry.size(); ++pass) {
            const uint32_t packets = word(part + kPartStreams + pass * kStreamsBytes);
            if (listFogged(word(part + kPartGeometry[pass]), packets)) {
                return true;
            }
        }
    }
    return false;
}

/** Says whether a surface of the level in play turns fog on. The strips are read once for a level,
 *  since the guest never changes them. */
bool Call::levelFogged() {
    const int32_t count = sword(globals.bgNumRooms);
    const uint32_t table = word(globals.roomprops);
    if (!table || count <= 0 || count > kMaxShotRooms) {
        return false;
    }
    FogSeen now{word(globals.level), table, static_cast<uint32_t>(count)};
    const bool same_level = g_fog_seen && g_fog_seen->level == now.level;
    if (!same_level || g_fog_seen->table != table || g_fog_seen->count != now.count) {
        for (uint32_t room = 1; !now.fogged && room <= now.count; ++room) {
            now.fogged = roomFogged(room);
        }
        g_fog_seen = now;
    }
    return g_fog_seen->fogged;
}

/** Asks once for each tick who draws the rooms, before the guest builds its draw lists. */
void Call::propGfxRoomPreproc() {
    g_rooms_taken = g_room_hooks.takes_rooms && g_room_hooks.takes_rooms(levelFogged());
    runBody();
}

/** The list the guest still draws of a geometry list: its environment mapped chunks, whose texture
 *  coordinates the game works out from the view. Zero when it has none. A list that also holds
 *  other chunks is copied without them into the memory of the draw list. */
uint32_t Call::reflective(uint32_t list) {
    std::vector<uint32_t> kept;
    uint32_t count = 0;
    for (; list && sword(list + count * kChunkBytes + kChunkFormat) >= 0; ++count) {
        if (count == kMaxChunks) {
            throw std::runtime_error("The guest holds a geometry list without an end");
        }
        if (word(list + count * kChunkBytes + kChunkFormat) == kReflectiveFormat) {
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
    const uint32_t copy = word(session().curbufat);
    slot(session().curbufat) = copy + bytes;
    slot(session().dballoc) += bytes;
    uint8_t *out = memory<uint8_t>(copy, bytes);
    std::memset(out, 0, bytes);
    for (const uint32_t record : kept) {
        std::memcpy(out, memory<uint8_t>(record, kChunkBytes), kChunkBytes);
        out += kChunkBytes;
    }
    slot(copy + records * kChunkBytes + kChunkFormat) = UINT32_MAX;
    return copy;
}

/** Lets the guest draw a room with the geometry of its own prop hidden, but for what is environment
 *  mapped. A part without geometry draws nothing, and the guest still lights its lamps. The
 *  geometry is put back right after, so nothing else of the guest ever sees it gone. */
void Call::drawBare(uint32_t room) {
    const uint32_t model = roomModel(room);
    const uint32_t parts = model ? word(model) : 0;
    std::vector<std::array<uint32_t, kPartGeometry.size()>> held(parts);
    for (uint32_t i = 0; i < parts; ++i) {
        const uint32_t part = model - (i + 1) * kPartBytes;
        for (size_t pass = 0; pass < kPartGeometry.size(); ++pass) {
            held[i][pass] = word(part + kPartGeometry[pass]);
            slot(part + kPartGeometry[pass]) = reflective(held[i][pass]);
        }
    }
    runBody();
    for (uint32_t i = 0; i < parts; ++i) {
        const uint32_t part = model - (i + 1) * kPartBytes;
        for (size_t pass = 0; pass < kPartGeometry.size(); ++pass) {
            slot(part + kPartGeometry[pass]) = held[i][pass];
        }
    }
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

/** Puts a mark into the draw list, or nothing for zero. */
void Call::markWorld(uint64_t id) {
    if (id) {
        kickNativeDraw(id);
    }
}

/** Tells the host what this view shows, then lets the guest draw what it still draws. The world
 *  begins here and goes on through the effects that lvGfx draws after it. */
void Call::bgGfx() {
    GameRoomShot shot;
    const bool hears_rooms = g_rooms_taken && g_room_hooks.view;
    const bool asked = hears_rooms || g_room_hooks.world;
    const bool seen = asked && shotCamera(shot);
    g_world = seen && g_room_hooks.world ? g_room_hooks.world(shot) : 0;
    markWorld(g_world);
    if (seen && hears_rooms) {
        shot.level = word(globals.level);
        shotRooms(shot);
        g_room_hooks.view(shot);
        g_view_heard = true;
    }
    runBody();
    g_view_heard = false;
}

/** Appends a packet that names a native draw to the draw list of the guest, taking the room for
 *  it as memdbAlloc does. */
void Call::kickNativeDraw(uint64_t id) {
    const uint32_t packet = word(session().curbufat);
    slot(session().curbufat) = packet + kPacketBytes;
    slot(session().dballoc) += kPacketBytes;
    const uint32_t words[] = {kUnpackTwo,
                              kGifLoopOnce,
                              kGifOneRegister,
                              kGifAd,
                              0,
                              static_cast<uint32_t>(id),
                              static_cast<uint32_t>(id >> kWordBits),
                              kNativeDrawRegister,
                              0,
                              kKick,
                              kFlush,
                              0};
    static_assert(sizeof words == kPacketBytes);
    std::memcpy(memory<uint8_t>(packet, kPacketBytes), words, sizeof words);
    const uint32_t tag = word(session().gfxtag);
    *memory<uint16_t>(tag) = kPacketBytes / kDmaTagBytes;
    *memory<uint8_t>(tag + kTagKindByte) = kRefTag;
    slot(tag + kTagAddress) = packet;
    slot(session().gfxtag) = tag + kDmaTagBytes;
}

/** Ends the world of a view: lvGfx draws the screen effects, the HUD and the menus from here on. */
void Call::ipGfx() {
    if (g_world && g_room_hooks.still) {
        markWorld(g_room_hooks.still());
    }
    g_world = 0;
    runBody();
}

/** Names the host's draw of a room where the guest would draw it, then lets the guest draw the
 *  props that stand in it. The weapon of a player moves with the view, so it stands still. */
void Call::propGfxRoom() {
    const uint32_t room = arg(0);
    if (g_world && g_room_hooks.still && room - kWeaponRoom < kViews) {
        markWorld(g_room_hooks.still());
        runBody();
        markWorld(g_world);
        return;
    }
    const bool level_room = room >= 1 && sword(globals.bgNumRooms) >= sarg(0);
    if (g_view_heard && g_room_hooks.room && level_room) {
        if (const uint64_t id = g_room_hooks.room(room, arg(1))) {
            kickNativeDraw(id);
        }
    }
    if (g_rooms_taken && level_room) {
        drawBare(room);
        return;
    }
    runBody();
}
