// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
extern "C" {
#include "g_promote.h"
}
#include "sys/sys_clouds.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct R5900Context;

/** Where the waves of the front end wallpaper stood when it was last drawn, if it was drawn since
 *  the last call. The call forgets it. */
std::optional<dfs::sys::CloudPhase> game_take_menu_wallpaper();

struct IopCall;

/** The host services the game calls. Addresses in a SIF call are guest addresses, including the
 * completion callback. */
struct game_import_t {
    void (*kernel_trap)(int number, R5900Context *ctx);
    bool (*sif_call)(const IopCall &call);
    uint64_t (*mmio_read)(uint32_t addr, int width, R5900Context *ctx);
    void (*mmio_write)(uint32_t addr, int width, uint64_t value, R5900Context *ctx);
    void (*mmio_write128)(uint32_t addr, const uint8_t *data);
};

/** Runs the guest a little further. The boot calls it until the program ends. */
using GuestDriver = std::function<void()>;

/** The game entry the host receives from GetGameAPI and uses to boot the guest. */
class game_export_t {
    game_import_t host;
    explicit game_export_t(game_import_t imports) : host(imports) {}
    friend std::optional<game_export_t> GetGameAPI(game_import_t);

  public:
    /** Runs the program one field after the other. */
    int boot(uint8_t *rdram, uint32_t entry) const;
    /** Runs the program as far as the driver steps it, until it ends. */
    int boot(uint8_t *rdram, uint32_t entry, const GuestDriver &drive) const;
};

std::optional<game_export_t> GetGameAPI(game_import_t imports);
/** Poses every matrix of a character as it stands some game frames from now, calls read, and then
 *  puts the guest back as it was. False when the object holds no character with matrices. Empty
 *  where no guest stands behind the call. */
using GamePose =
    std::function<bool(uint32_t object, float frames, const std::function<void()> &read)>;
/** The poser over a guest as it stands inside a call. */
GamePose game_pose(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime);
/** Hears what happens to characters. An empty entry hears nothing, and then no guest byte changes.
 */
struct GameBodyHooks {
    /** A kill, with the guest addresses of the killer, zero for none, and of the victim. */
    void (*killed)(uint32_t killer, uint32_t victim, const GamePose &pose) = nullptr;
    /** The guest rebuilt every bone matrix of an object, whose prop is a character. */
    void (*posed)(uint32_t object, uint32_t prop) = nullptr;
    /** The guest animated the root alone of a character that no viewport shows. */
    void (*moved)(uint32_t object, uint32_t prop) = nullptr;
    /** A hit that the guest records, with the guest addresses of the shooter, zero for none, and
     *  of the target, and the body part the guest names. A killing hit is one too. */
    void (*hit)(uint32_t shooter, uint32_t victim, uint32_t part) = nullptr;
    /** An explosion that lives this tick, before it damages anything: its particle, its centre and
     *  its radius. */
    void (*blasted)(uint32_t particle, const float *centre, float radius) = nullptr;
    /** The guest rebuilt every bone matrix of a corpse, the copy of a dead character that it
     *  leaves behind and fades. */
    void (*corpse)(uint32_t object, uint32_t prop) = nullptr;
};
/** Where the active version keeps what fades a corpse: its spawn transitions, the flags of its
 *  corpse records, and the override state that shows an object unfaded. All zero without one. */
struct GameCorpseTable {
    uint32_t transitions = 0, used = 0, unfaded = 0;
};
/** The corpse table of the active version. */
GameCorpseTable game_corpse_table();
/** The red, green and blue channels of a guest colour. */
inline constexpr int kGameColourChannels = 3;
/** The cells of a guest matrix of four rows and four columns. */
inline constexpr int kGameMatrixCells = 16;
/** The share of each colour channel that the animated light of a room leaves this frame. */
struct GameRoomLight {
    uint32_t room = 0;
    float scale[kGameColourChannels] = {1, 1, 1};
    /** What the guest itself multiplies the painted colours of the room by, above the least light
     *  that it leaves them: red, green, blue and alpha. All 1 is a room that it does not tint. */
    std::array<float, kGameColourChannels + 1> painted{1, 1, 1, 1};
};
/** What the view of one player shows in this tick. */
struct GameRoomShot {
    uint32_t player = 0, level = 0; /**< The level is the number of its background file. */
    /** Row major for row vectors, clip = [x y z 1] * m, with depth 0 at the near plane and w at
     *  the far plane, as a MoTech clip space draw takes it. */
    float view_projection[kGameMatrixCells] = {};
    float near_plane = 0, far_plane = 0;
    std::vector<uint32_t> rooms;       /**< The rooms the guest draws for this view. */
    std::vector<GameRoomLight> lights; /**< Every room of the level, empty without room lights. */
};
/** Lets the host draw the rooms of a level in place of the guest, and hear which draws are the
 * world and which stand still. Empty members leave the guest as it is, and then no guest byte
 * changes.
 */
struct GameRoomHooks {
    /** Says whether the host draws the rooms of the level in play. The guest then leaves its room
     *  geometry out. It still visits every room, which switches the lamps of the room on and draws
     *  their glow, and draws everything that stands in it. */
    bool (*takes_rooms)() = nullptr;
    /** Hears each view whose rooms the host takes, before the guest draws it. */
    void (*view)(const GameRoomShot &shot) = nullptr;
    /** Names the native draw of one pass of a room of the view last heard, zero for none. The guest
     *  draw list gets a packet that names it where the guest would draw the room, so it lands in
     *  the same target with the same scissor. Pass 0 is opaque and pass 1 translucent. The value
     *  goes into guest memory, so it MUST be the same on every machine of a match: a name that the
     *  host works out from the game, never an id that its own process counts. */
    uint64_t (*room)(uint32_t room, uint32_t pass) = nullptr;
    /** Names the native draw that marks what the guest draws from here on as the world of this
     * view, zero for no mark. Asked for once for each view, whoever draws the rooms. */
    uint64_t (*world)(const GameRoomShot &shot) = nullptr;
    /** Names the one that marks what follows as still: the weapon in the hand of the player, and
     *  everything from the screen effects on. */
    uint64_t (*still)() = nullptr;
};
/** Installs the room hooks, or takes them away with empty ones. */
void game_set_room_hooks(const GameRoomHooks &hooks);
/** What the view of a player turns in one tick, in 1/2^32 of a full turn. A positive yaw turns left
 *  and a positive pitch looks up. */
struct GameLookTurn {
    int32_t yaw = 0, pitch = 0;
};
/** The view of a player: the guest controller that drives it, its angles in degrees, the share of
 *  the normal field of view it shows, which a scope makes smaller, and whether the player aims with
 *  the crosshair. */
struct GameView {
    uint32_t controller = 0;
    float heading = 0, pitch = 0, zoom = 1;
    bool aiming = false;
};
/** Lets the host turn the view of a player beside its sticks. Empty members leave the view to the
 *  guest, and then no guest byte changes. */
struct GameLookHooks {
    /** Gives what the view of the player on a controller turns before its tick, and forgets it. */
    GameLookTurn (*take)(uint32_t controller) = nullptr;
    /** Hears the view after the tick of a player. */
    void (*settled)(const GameView &view) = nullptr;
    /** Hears that a player spawned or was moved to a start. */
    void (*placed)(const GameView &view) = nullptr;
    /** Hears that the camera cut to another mode, as for a scene or a death. */
    void (*cut)() = nullptr;
};
/** Installs the look hooks, or takes them away with empty ones. */
void game_set_look_hooks(const GameLookHooks &hooks);
/** Takes the turn of a controller for a recorded tick. Gives the word its demo record holds, and
 *  the next player tick turns by exactly that. */
uint32_t game_look_record(uint32_t controller);
/** Gives the next player tick the turn of a demo record. */
void game_look_replay(uint32_t record);
/** Gives the bytes of a file that the host brings, by the name the packs of the disc use, such as
 *  ob/chrs/chr01.raw, or nothing to look in the packs of the disc. The bytes stay for the run. */
using GameFileSource = std::function<std::optional<std::span<const uint8_t>>(std::string_view)>;
/** Installs the files of the host, or takes them away with an empty source. */
void game_set_file_source(GameFileSource source);
/** Where a file of the disc starts and how many bytes it has. */
struct GameDiscPlace {
    uint32_t sector = 0, size = 0;
};
/** Finds a file by its path on the disc, such as \\PAK\\MISC.PAK;1. It throws for one that is not
 *  there, since the guest would ask again for ever. */
using GameDiscSearch = std::function<GameDiscPlace(const std::string &)>;
/** Installs the search of the disc, or takes it away with an empty one. */
void game_set_disc_search(GameDiscSearch search);
/** Reads whole sectors of the open disc into memory. */
using GameDiscRead = std::function<void(uint32_t sector, uint32_t count, uint8_t *to)>;
/** Installs the reader of the disc, or takes it away with an empty one. */
void game_set_disc_read(GameDiscRead read);
/** The rows of the character table that no character of the disc has, in all three editions. */
inline constexpr std::array<uint32_t, 13> kGameBlankRows = {25, 39, 59, 65, 66, 67, 68,
                                                            73, 74, 75, 76, 77, 78};
/** The sounds that all characters of the host share, since the sound table cannot grow. */
inline constexpr uint32_t kGameCastSounds = 17;
/** The most lines of death that one character has, and the most of pain that it is given. */
inline constexpr size_t kGameCastDeaths = 6;
/** One line of a character: a file that the host brings, how fast the sound chip plays it and how
 *  loud, in percent. */
struct GameCastSound {
    std::string file;
    uint16_t pitch = 0, volume = 0;
};
/** A character of the host in a blank row of the character table. */
struct GameCastRow {
    uint32_t row = 0;
    std::string title;
    std::vector<GameCastSound> pain, death;
    std::optional<GameCastSound> select; /**< Spoken when a player confirms the character. */
};
/** A character of the host on Character Select, after its player confirmed it. */
struct GameStage {
    uint32_t row = 0, object = 0, prop = 0; /**< Its row and where the guest keeps it. */
    float seconds = 0;                      /**< Since the player confirmed it. */
    /** The camera, as GameRoomShot has it. Nothing is seen while seen is false. */
    float view_projection[kGameMatrixCells] = {};
    bool seen = false;
};
/** Shows the characters of the host on their stages. */
struct GameStageShow {
    /** Poses a character right after the guest animated it, before the guest copies its bones for
     *  the draw. */
    std::function<void(const GameStage &)> pose;
    /** Names the native draw that comes with a character, zero for none. */
    std::function<uint64_t(const GameStage &)> draw;
};
/** Installs what shows the characters of the host, or takes it away with an empty one. */
void game_set_stage_show(GameStageShow show);
/** Writes the characters of the host into the program that lies in ram, before it starts, and
 *  offers them on Character Select and for the bots. Throws for a row that is not blank. */
void game_set_cast(uint8_t *ram, std::span<const GameCastRow> rows);
/** Installs the listener of the characters, or takes it away with an empty one. */
void game_set_body_hooks(const GameBodyHooks &hooks);
/** Tells whether the guest is playing a recorded demo. A replay repeats the console's simulation,
 *  so no listener that could change guest state runs while one plays. */
bool game_demo_replaying(const uint8_t *ram);
/** Gives the hooks that stand on a guest function the way to run its guest code. The host that
 *  interprets the guest sets it before the first frame. */
void game_set_body_runner(game_native_fn runner);
/** The runner that is set, or null. */
game_native_fn game_body_runner();
/** The listener that is installed. */
const GameBodyHooks &game_body_hooks();
bool game_register_native_promotions(const char *version);
/** The host side of demos. Empty members leave that part of the game alone. */
struct GameDemoHooks {
    /** The bytes of the host file of a demo number, or nothing for the disc file. */
    std::function<std::optional<std::string>(uint32_t)> load{};
    /** The demo numbers the idle title screen plays in turn. Needed with load. */
    std::vector<uint32_t> cycle{};
    /** A demo the title screen starts at once after the boot, or zero. */
    uint32_t play_first = 0;
    /** Takes the bytes of a recording of the next played level. */
    std::function<void(const std::string &)> recorded{};
};
/** Installs the demo hooks for the selected version. Call it after GetGameAPI and before the boot.
 *  False when the version is unknown or a function slot is taken. */
bool game_set_demo_hooks(const GameDemoHooks &hooks);
/** Hands over a recording that no later level ended. */
void game_finish_demo_recording();
/** Records one tick from guest memory, as the joypad hook does. For tests. */
void game_demo_record_tick(uint8_t *ram);
/** The view widening of one camera player: its address and the last tangent, as the game wrote it
 *  and as it was widened. */
struct GameViewSlot {
    uint32_t player = 0;
    float last[2] = {};
};
/** The camera players the game can have. */
inline constexpr int kGameViewSlots = 8;
/** The widening of every camera player, which a saved state holds. */
inline GameViewSlot g_view_slots[kGameViewSlots];
game_import_t shim_imports();
// Widens the horizontal frustum of the current camera player. The shim calls it after each guest
// matrix multiply with the destination address. A multiply that is not the player's combined matrix
// changes nothing.
void game_view_after_multiply(uint8_t *ram, uint32_t destination);
/** The guest addresses of the pointer to the level room records and of the room count. Both are
 * zero without an active version. */
struct GameRoomTable {
    uint32_t rooms = 0, count = 0;
};
/** Where the active version keeps its level rooms. */
GameRoomTable game_room_table();
// The guest address of the currentplayer pointer in the active version, for tests.
uint32_t game_view_player_pointer();
