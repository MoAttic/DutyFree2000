// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks on the room draw of the guest, on a faked guest memory: what a view tells the host, and
// that the room geometry is left out only while the host takes the rooms.
#include "dfs_check.h"
#include "g_public.h"
#include "ps2_runtime.h"
#include <cassert>
#include <cmath>
#include <cstring>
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
    uint32_t gfx, preproc, viewbg, currentplayer, level, rooms, roomdata, roomlights;
};
constexpr Edition kEditions[] = {
    {"us-2.0", 0x00256830, 0x0026FD40, 0x003AE4A4, 0x003AFA24, 0x003AE760, 0x003AEA54, 0x00357330,
     0x003AFB1C},
    {"us-1.1", 0x00253D40, 0x0026CE20, 0x003A250C, 0x003A40A4, 0x003A2A30, 0x003A30C0, 0x0034C140,
     0x003A4238},
    {"eu", 0x00256B60, 0x00270070, 0x003C86F4, 0x003C9C8C, 0x003C89B0, 0x003C8CBC, 0x003576C0,
     0x003C9D84},
};
/** The faked records: a player, its two matrices, the room views and the room lights. */
constexpr uint32_t kPlayer = 0x00700000, kProjection = 0x00701000, kCombined = 0x00701100,
                   kViews = 0x00702000, kLights = 0x00703000;
constexpr uint32_t kPlayerProjection = 0x6E0, kPlayerCombined = 0x6E8;
constexpr uint32_t kRoomViewBytes = 20, kRoomLightBytes = 28, kRoomLightCur = 24;
constexpr uint32_t kLevel = 7, kRooms = 5, kPlayerIndex = 1;
constexpr float kNear = 0.5f, kFar = 200.0f;

/** The one guest memory of this test. A second one would not fit the CPU budget. */
std::vector<uint8_t> g_ram(PS2_RAM_SIZE);
const Edition *g_edition;
bool g_takes;
/** What viewbg held while each guest body ran, and the views the host heard. */
std::vector<uint32_t> g_body_saw;
std::vector<GameRoomShot> g_shots;

void put(uint32_t address, uint32_t value) {
    std::memcpy(g_ram.data() + address, &value, sizeof value);
}

uint32_t get(uint32_t address) {
    uint32_t value = 0;
    std::memcpy(&value, g_ram.data() + address, sizeof value);
    return value;
}

void guest_body(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    g_body_saw.push_back(get(g_edition->viewbg));
    ctx->pc = getRegU32(ctx, 31);
}

void call(uint32_t address) {
    static PS2Runtime runtime{shim_imports()};
    R5900Context ctx{};
    game_promote_lookup(address)(g_ram.data(), &ctx, &runtime);
}

/** Builds one view of a level as the guest holds it just before it draws it. */
void fill_guest(const Edition &edition) {
    put(edition.viewbg, 1);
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
        std::memcpy(g_ram.data() + kViews + room * kRoomViewBytes, views[room - 1],
                    kRoomViewBytes);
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
    assert(shot.lights[0].room == 1 && shot.lights[0].scale[0] == 1 && shot.lights[0].scale[2] == 1);
    assert(shot.lights[1].room == 2 && shot.lights[1].scale[0] == 1);
    assert(near(shot.lights[1].scale[1], 0.2f) && shot.lights[1].scale[2] == 0);
}

/** One tick of the guest: the draw lists, then the view. */
void tick() {
    g_body_saw.clear();
    g_shots.clear();
    call(g_edition->preproc);
    call(g_edition->gfx);
    assert(get(g_edition->viewbg) == 1);
}

bool takes() {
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
    assert((g_body_saw == std::vector<uint32_t>{1, 1}) && g_shots.empty());
    game_set_room_hooks({takes, heard});
    g_takes = false;
    tick();
    assert((g_body_saw == std::vector<uint32_t>{1, 1}) && g_shots.empty());
    assert(records() == before);
}

void host_takes_the_rooms() {
    game_set_room_hooks({takes, heard});
    g_takes = true;
    tick();
    // Only the draw lists are built without the room props.
    assert((g_body_saw == std::vector<uint32_t>{0, 1}));
    assert(g_shots.size() == 1);
    check_shot(g_shots[0]);
}

void views_without_a_camera_tell_nothing() {
    put(g_edition->currentplayer, 0);
    tick();
    assert((g_body_saw == std::vector<uint32_t>{0, 1}) && g_shots.empty());
    put(g_edition->currentplayer, kPlayer);
    // A projection without planes is no camera.
    put(kProjection + 14 * 4, 0);
    tick();
    assert(g_shots.empty());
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
