// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the room draw of the guest, on a faked guest memory: what a view tells the host, and
// that the room geometry is hidden only while the host takes the rooms, with the lamps still lit.
#include "dfs_check.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

// The guest function table the promoted dispatch is built against. No guest code runs here.
constexpr uint32_t kTextBase = 0x200000, kTextEnd = 0x300000;
PS2Runtime::RecompiledFunction g_ps2RecompiledFunctionTable[(kTextEnd - kTextBase) / 4]{};
const uint32_t g_ps2RecompiledFunctionTableBase = kTextBase;
const uint32_t g_ps2RecompiledFunctionTableEnd = kTextEnd;

namespace {
/** Where one edition keeps the functions and the data the hooks use, from the decompilation. */
struct Edition {
    const char *name;
    uint32_t gfx, preproc, roomprops, currentplayer, level, rooms, roomdata, roomlights;
    uint32_t room, gfxtag, curbufat, dballoc, effects;
};
constexpr Edition kEditions[] = {
    {"us-2.0", 0x00256830, 0x0026FD40, 0x003AEA60, 0x003AFA24, 0x003AE760, 0x003AEA54, 0x00357330,
     0x003AFB1C, 0x0026FE08, 0x003ADB90, 0x003AFE14, 0x003AE280, 0x00296678},
    {"us-1.1", 0x00253D40, 0x0026CE20, 0x003A30CC, 0x003A40A4, 0x003A2A30, 0x003A30C0, 0x0034C140,
     0x003A4238, 0x0026CEE0, 0x003A22A8, 0x003A4514, 0x003A22F4, 0x002934E0},
    {"eu", 0x00256B60, 0x00270070, 0x003C8CC8, 0x003C9C8C, 0x003C89B0, 0x003C8CBC, 0x003576C0,
     0x003C9D84, 0x00270138, 0x003C6710, 0x003CA014, 0x003C84D4, 0x00296998},
};
/** The faked records: a player, its two matrices, the room views and the room lights. */
constexpr uint32_t kPlayer = 0x00700000, kProjection = 0x00701000, kCombined = 0x00701100,
                   kViews = 0x00702000, kLights = 0x00703000;
constexpr uint32_t kPlayerProjection = 0x6E0, kPlayerCombined = 0x6E8;
constexpr uint32_t kRoomViewBytes = 20, kRoomLightBytes = 28, kRoomLightCur = 24;
constexpr uint32_t kLevel = 7, kRooms = 5, kPlayerIndex = 1;
constexpr float kNear = 0.5f, kFar = 200.0f;
/** The faked room props: their table, a prop with its object, and the model, which its two parts
 * lie before. The second part holds a lamp, whose brightness byte the guest sets as it draws the
 * part. */
constexpr uint32_t kProps = 0x00705000, kProp = 0x00705100, kObject = 0x00705200,
                   kModel = 0x00705400, kLamp = 0x00705500;
constexpr uint32_t kPropObject = 32, kParts = 2, kPartBytes = 80, kOpaque = 8, kGlass = 12;
constexpr uint32_t kGeometry = 0x00706000;
/** The bytes of one geometry list of the faked room, of a chunk record, and where a record keeps
 * its format. Each list here holds one chunk of format 0 and its end. */
constexpr uint32_t kListBytes = 0x100, kChunkBytes = 24, kChunkFormat = 20;
constexpr uint32_t kListEnd = UINT32_MAX;
/** Where the faked room keeps its strips, which start with a GIF tag each, and where a part names
 *  them for each pass. */
constexpr uint32_t kStrips = 0x00707000, kStripBytes = 16, kStripEnd = 0x8000;
constexpr uint32_t kPartStreams = 20, kStreamsBytes = 24, kChunkFirstStrip = 4, kChunkStrips = 8;
/** The second word of the GIF tag of a strip: textured and shaded, and the same with fog. */
constexpr uint32_t kPlainTag = 0x302EC000, kFogTag = kPlainTag | 0x00100000;
/** Where the draw list of the faked guest takes its tags and its packets. */
constexpr uint32_t kTags = 0x00710000, kPackets = 0x00711000, kPacketBytes = 48;

/** The one guest memory of this test. A second one would not fit the CPU budget. */
std::vector<uint8_t> g_ram(PS2_RAM_SIZE);
const Edition *g_edition;
bool g_takes, g_fogged;
/** The parts of the room prop that still had geometry while each guest body ran, and the views the
 *  host heard. */
std::vector<uint32_t> g_body_saw;
std::vector<GameRoomShot> g_shots;
/** The room and pass the next guest body draws as bgGfx does, and the rooms the host was asked
 *  for. */
std::optional<std::pair<uint32_t, uint32_t>> g_draws_room;
std::vector<std::pair<uint32_t, uint32_t>> g_asked;
/** The formats of the chunks of the first opaque list, as the last guest body saw them. */
std::vector<uint32_t> g_formats_seen;

void put(uint32_t address, uint32_t value) {
    std::memcpy(g_ram.data() + address, &value, sizeof value);
}

/** Where the opaque and the translucent list of a part lie. */
uint32_t opaque_list(uint32_t part) {
    return kGeometry + part * kListBytes;
}
uint32_t glass_list(uint32_t part) {
    return kGeometry + (kParts + part) * kListBytes;
}

/** Writes a geometry list of one chunk for each format, and its end. */
void put_list(uint32_t at, const std::vector<uint32_t> &formats) {
    for (const uint32_t format : formats) {
        put(at, format * 100 + 7);
        put(at + kChunkFormat, format);
        at += kChunkBytes;
    }
    put(at + kChunkFormat, kListEnd);
}

uint32_t get(uint32_t address) {
    uint32_t value = 0;
    std::memcpy(&value, g_ram.data() + address, sizeof value);
    return value;
}

void call(uint32_t address, uint32_t first = 0, uint32_t second = 0) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    ctx.r[4] = _mm_cvtsi32_si128(static_cast<int>(first));
    ctx.r[5] = _mm_cvtsi32_si128(static_cast<int>(second));
    game_promote_lookup(address)(g_ram.data(), &ctx, &runtime);
}

/** The lists of geometry that the parts of the faked room hold. */
uint32_t geometry_lists() {
    uint32_t lists = 0;
    for (uint32_t part = 1; part <= kParts; ++part) {
        const uint32_t at = kModel - part * kPartBytes;
        lists += (get(at + kOpaque) != 0 ? 1u : 0u) + (get(at + kGlass) != 0 ? 1u : 0u);
    }
    return lists;
}

void guest_body(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_body_saw.push_back(geometry_lists());
    g_formats_seen.clear();
    for (uint32_t at = get(kModel - kPartBytes + kOpaque);
         at != 0 && get(at + kChunkFormat) != kListEnd; at += kChunkBytes) {
        // Each record keeps the rest of its chunk, here its texture.
        assert(get(at) == get(at + kChunkFormat) * 100 + 7);
        g_formats_seen.push_back(get(at + kChunkFormat));
    }
    // partGfx sets the lamp of a part whether or not the part has geometry.
    put(kLamp, 0xFF);
    ctx->pc = getRegU32(ctx, 31);
    if (const auto draws = std::exchange(g_draws_room, std::nullopt)) {
        call(g_edition->room, draws->first, draws->second);
    }
}

/** Builds one view of a level as the guest holds it just before it draws it. */
void fill_guest(const Edition &edition) {
    put(edition.roomprops, kProps);
    for (uint32_t room = 1; room <= kRooms; ++room) {
        put(kProps + room * 4, room == 1 ? kProp : 0);
    }
    put(kProp + kPropObject, kObject);
    put(kObject, kModel);
    put(kModel, kParts);
    for (uint32_t part = 1; part <= kParts; ++part) {
        put(kModel - part * kPartBytes + kOpaque, opaque_list(part));
        put(kModel - part * kPartBytes + kGlass, glass_list(part));
        put_list(opaque_list(part), {0});
        put_list(glass_list(part), {0});
    }
    put(edition.level, kLevel);
    put(edition.rooms, kRooms);
    put(edition.currentplayer, kPlayer);
    put(kPlayer, kPlayerIndex);
    put(kPlayer + kPlayerProjection, kProjection);
    put(kPlayer + kPlayerCombined, kCombined);
    // The guest projection maps the near plane to -w and the far plane to w.
    float m[16] = {};
    m[0] = 2;
    m[5] = 3;
    m[10] = -(kNear + kFar) / (kFar - kNear);
    m[11] = -1;
    m[14] = -(kNear * kFar * 2) / (kFar - kNear);
    std::memcpy(g_ram.data() + kProjection, m, sizeof m);
    std::memcpy(g_ram.data() + kCombined, m, sizeof m);
    put(edition.roomdata + kPlayerIndex * 4, kViews);
    // Portal depth, then left, top, right and bottom: seen, too deep, off screen, never reached,
    // and seen at the last depth that is drawn.
    const int32_t views[kRooms][5] = {{0, 0, 0, 100, 100},
                                      {25, 0, 0, 100, 100},
                                      {1, 700, 0, 800, 100},
                                      {-1, 0, 0, 100, 100},
                                      {24, 639, 0, 640, 100}};
    for (uint32_t room = 1; room <= kRooms; ++room) {
        std::memcpy(g_ram.data() + kViews + room * kRoomViewBytes, views[room - 1], kRoomViewBytes);
        put(kLights + room * kRoomLightBytes + kRoomLightCur, 0xFFFFFFFFu);
    }
    put(kLights + 2 * kRoomLightBytes + kRoomLightCur, 0xFF330000u);
    put(edition.roomlights, kLights);
}

bool near(float a, float b) {
    return std::fabs(a - b) <= 1e-4f * (1.0f + std::fabs(b));
}

/** The clip depth and w of a point straight ahead at a distance. */
void depth_at(const float (&m)[16], float distance, float &z, float &w) {
    z = -distance * m[10] + m[14];
    w = -distance * m[11] + m[15];
}

void check_shot(const GameRoomShot &shot) {
    assert(shot.player == kPlayerIndex && shot.level == kLevel);
    assert(near(shot.near_plane, kNear) && near(shot.far_plane, kFar));
    assert(shot.view_projection[0] == 2 && shot.view_projection[5] == 3);
    float z = 0, w = 0;
    depth_at(shot.view_projection, kNear, z, w);
    assert(near(z, 0) && near(w, kNear));
    depth_at(shot.view_projection, kFar, z, w);
    assert(near(z, kFar) && near(w, kFar));
    assert((shot.rooms == std::vector<uint32_t>{1, 5}));
    assert(shot.lights.size() == kRooms);
    assert(shot.lights[0].room == 1 && shot.lights[0].scale[0] == 1 &&
           shot.lights[0].scale[2] == 1);
    for (const float share : shot.lights[0].painted) {
        assert(share == 1);
    }
    // The game tints painted colours from the low byte on, red first, in parts of 256.
    const float (&tint)[4] = shot.lights[1].painted;
    assert(tint[0] == 0 && tint[1] == 0 && tint[2] == 51 / 256.0f && tint[3] == 255 / 256.0f);
    assert(shot.lights[1].room == 2 && shot.lights[1].scale[0] == 1);
    assert(near(shot.lights[1].scale[1], 0.2f) && shot.lights[1].scale[2] == 0);
}

/** One tick of the guest: the draw lists, then the view. */
void tick() {
    g_body_saw.clear();
    g_shots.clear();
    call(g_edition->preproc);
    call(g_edition->gfx);
    assert(geometry_lists() == 2 * kParts);
}

bool takes(bool fogged) {
    g_fogged = fogged;
    return g_takes;
}

void heard(const GameRoomShot &shot) {
    g_shots.push_back(shot);
}

/** The faked records of the player, the matrices, the views and the lights. A copy of the whole
 *  guest memory would not fit the CPU budget. */
std::vector<uint8_t> records() {
    return {g_ram.begin() + kPlayer, g_ram.begin() + kLights + 0x1000};
}

void guest_draws_its_rooms() {
    const std::vector<uint8_t> before = records();
    game_set_room_hooks({});
    tick();
    assert((g_body_saw == std::vector<uint32_t>{4, 4}) && g_shots.empty());
    game_set_room_hooks({takes, heard});
    g_takes = false;
    tick();
    assert((g_body_saw == std::vector<uint32_t>{4, 4}) && g_shots.empty());
    assert(records() == before);
}

void host_takes_the_rooms() {
    game_set_room_hooks({takes, heard});
    g_takes = true;
    tick();
    // The draw lists hold the room props as ever. Their geometry is hidden room by room.
    assert((g_body_saw == std::vector<uint32_t>{4, 4}));
    assert(g_shots.size() == 1);
    check_shot(g_shots[0]);
}

void views_without_a_camera_tell_nothing() {
    put(g_edition->currentplayer, 0);
    tick();
    assert((g_body_saw == std::vector<uint32_t>{4, 4}) && g_shots.empty());
    put(g_edition->currentplayer, kPlayer);
    // A projection without planes is no camera.
    put(kProjection + 14 * 4, 0);
    tick();
    assert(g_shots.empty());
}
uint64_t names_room(uint32_t room, uint32_t pass) {
    g_asked.push_back({room, pass});
    return room == 1 ? 0x100000002ull : 0;
}

/** Runs one tick in which the guest draws one pass of one room. */
void tick_drawing(uint32_t room, uint32_t pass) {
    g_asked.clear();
    put(g_edition->gfxtag, kTags);
    put(g_edition->curbufat, kPackets);
    put(g_edition->dballoc, 0);
    call(g_edition->preproc);
    g_draws_room = {room, pass};
    call(g_edition->gfx);
}

/** A room the host names gets a packet in the draw list, of the shape dlLabel appends. */
void the_host_room_goes_into_the_draw_list() {
    game_set_room_hooks({takes, heard, names_room});
    g_takes = true;
    tick_drawing(1, 1);
    assert((g_asked == std::vector<std::pair<uint32_t, uint32_t>>{{1, 1}}));
    assert(get(g_edition->curbufat) == kPackets + kPacketBytes);
    assert(get(g_edition->dballoc) == kPacketBytes);
    assert(get(g_edition->gfxtag) == kTags + 16);
    assert(get(kTags) == (3u | 0x30u << 24) && get(kTags + 4) == kPackets);
    const uint32_t expected[] = {0x6c028000, 0x8001, 0x10000000, 0xE,        0,          2,
                                 1,          0x7e,   0,          0x140007fc, 0x11000000, 0};
    assert(std::memcmp(g_ram.data() + kPackets, expected, sizeof expected) == 0);
    // A room the host draws nothing of, and the prop lists past the rooms of the level, add none.
    tick_drawing(2, 0);
    assert(g_asked.size() == 1 && get(g_edition->gfxtag) == kTags);
    tick_drawing(209, 0);
    assert(g_asked.empty() && get(g_edition->curbufat) == kPackets);
    // Outside a view the host heard, the guest draws its props and nothing is named.
    g_takes = false;
    tick_drawing(1, 0);
    assert(g_asked.empty() && get(g_edition->gfxtag) == kTags);
    g_takes = true;
}

/** The weapon and the characters near a lamp are lit by its brightness byte, which the guest sets
 *  while it draws the room. So the guest draws a room the host takes too, without its geometry, and
 *  finds every part as it was afterwards. */
void a_taken_room_still_lights_its_lamps() {
    game_set_room_hooks({takes, heard, names_room});
    g_takes = true;
    for (const uint32_t pass : {0u, 1u}) {
        g_body_saw.clear();
        put(kLamp, 0);
        tick_drawing(1, pass);
        // The lists, then the view, and in it the room with no geometry.
        assert((g_body_saw == std::vector<uint32_t>{4, 4, 0}));
        assert(get(kLamp) == 0xFF && geometry_lists() == 2 * kParts);
        assert(get(kModel - kPartBytes + kGlass) == glass_list(1));
        assert(get(kModel - 2 * kPartBytes + kOpaque) == opaque_list(2));
    }
    // The weapon list, and every room that the guest draws itself, keep their geometry.
    g_body_saw.clear();
    call(g_edition->room, 201 + kPlayerIndex, 0);
    g_takes = false;
    tick_drawing(1, 0);
    assert((g_body_saw == std::vector<uint32_t>{4, 4, 4, 4}));
    g_takes = true;
}

/** A taken room keeps its environment mapped chunks in the guest's draw. A list that mixes them
 *  with others is copied without the others into the draw list, and put back afterwards. */
void the_guest_still_draws_what_is_environment_mapped() {
    game_set_room_hooks({takes, heard, names_room});
    g_takes = true;
    put_list(opaque_list(1), {0, 2, 0, 2});
    tick_drawing(1, 0);
    assert((g_formats_seen == std::vector<uint32_t>{2, 2}));
    // The packet of the host's room, then two records and the end in whole quadwords.
    assert(get(g_edition->curbufat) == kPackets + kPacketBytes + 80);
    assert(get(g_edition->dballoc) == kPacketBytes + 80);
    assert(get(kModel - kPartBytes + kOpaque) == opaque_list(1));
    // A list of nothing else needs no copy.
    put_list(opaque_list(1), {2});
    tick_drawing(1, 0);
    assert((g_formats_seen == std::vector<uint32_t>{2}));
    assert(get(g_edition->curbufat) == kPackets + kPacketBytes);
    put_list(opaque_list(1), {0});
}

/** Writes the strips of the translucent list of the first part and says what the host hears. */
bool hears_fog(uint32_t format, const std::vector<std::pair<uint32_t, uint32_t>> &tags) {
    put(kModel - kPartBytes + kPartStreams + kStreamsBytes, kStrips);
    put_list(glass_list(1), {format});
    put(glass_list(1) + kChunkFirstStrip, 1);
    put(glass_list(1) + kChunkStrips, static_cast<uint32_t>(tags.size()));
    for (uint32_t i = 0; i < tags.size(); ++i) {
        put(kStrips + (i + 1) * kStripBytes, tags[i].first);
        put(kStrips + (i + 1) * kStripBytes + 4, tags[i].second);
    }
    game_set_room_hooks({takes, heard, names_room});
    call(g_edition->preproc);
    return g_fogged;
}

/** The host hears whether the disc turns fog on for a surface that it would draw. */
void the_host_hears_of_fog() {
    assert(!hears_fog(0, {{4, kPlainTag}, {4 | kStripEnd, kPlainTag}}));
    assert(hears_fog(0, {{4, kPlainTag}, {4 | kStripEnd, kFogTag}}));
    // The strips are read once for a level.
    put(kStrips + 2 * kStripBytes + 4, kPlainTag);
    call(g_edition->preproc);
    assert(g_fogged);
    // Nothing past the last strip counts, and the guest itself draws an environment mapped chunk.
    assert(!hears_fog(0, {{4 | kStripEnd, kPlainTag}, {4, kFogTag}}));
    assert(!hears_fog(2, {{4 | kStripEnd, kFogTag}}));
    put(glass_list(1) + kChunkStrips, 0);
    put(glass_list(1) + kChunkFirstStrip, 0);
    put_list(glass_list(1), {0});
}

constexpr uint64_t kWorldMark = 71, kStillMark = 72;
uint64_t marks_world(const GameRoomShot &shot) {
    g_shots.push_back(shot);
    return kWorldMark;
}
uint64_t marks_still() {
    return kStillMark;
}

/** The native draws the packets of the draw list name, in order. */
std::vector<uint32_t> named() {
    std::vector<uint32_t> out;
    for (uint32_t at = kPackets; at < get(g_edition->curbufat); at += kPacketBytes) {
        out.push_back(get(at + 5 * 4));
    }
    return out;
}

/** The world of a view begins with its rooms, leaves out the weapon and ends at the screen effects,
 *  with the guest drawing its own rooms too. */
void the_world_is_marked_around_the_weapon() {
    game_set_room_hooks({takes, heard, names_room, marks_world, marks_still});
    g_takes = false;
    g_shots.clear();
    tick_drawing(2, 0);
    assert(g_shots.size() == 1 && near(g_shots[0].near_plane, kNear));
    assert((named() == std::vector<uint32_t>{kWorldMark}));
    call(g_edition->room, 201 + kPlayerIndex, 0);
    assert((named() == std::vector<uint32_t>{kWorldMark, kStillMark, kWorldMark}));
    call(g_edition->effects);
    assert(named().size() == 4 && named().back() == kStillMark);
    // Past its end nothing is marked, and a view without a camera has no world.
    call(g_edition->effects);
    call(g_edition->room, 201 + kPlayerIndex, 0);
    assert(named().size() == 4);
    put(g_edition->currentplayer, 0);
    tick_drawing(2, 0);
    assert(named().empty());
    put(g_edition->currentplayer, kPlayer);
    g_takes = true;
}
} // namespace

static int test_main() {
    for (const Edition &edition : kEditions) {
        g_edition = &edition;
        assert(game_register_native_promotions(edition.name));
        game_set_body_runner(guest_body);
        fill_guest(edition);
        if (&edition == kEditions) {
            guest_draws_its_rooms();
        }
        host_takes_the_rooms();
        the_host_room_goes_into_the_draw_list();
        a_taken_room_still_lights_its_lamps();
        the_guest_still_draws_what_is_environment_mapped();
        the_world_is_marked_around_the_weapon();
        the_host_hears_of_fog();
        game_set_room_hooks({takes, heard});
    }
    views_without_a_camera_tell_nothing();
    game_set_room_hooks({});
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
