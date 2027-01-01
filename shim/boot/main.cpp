// SPDX-License-Identifier: GPL-3.0-or-later
// Headless boot of the recompiled program. See qcommon for launch syntax.
#include "boot/disc_files.h"
#include "boot/game_bodies.h"
#include "boot/game_cast.h"
#include "boot/game_demo.h"
#include "boot/game_feet.h"
#include "boot/game_look.h"
#include "boot/game_mod.h"
#include "boot/game_open_packs.h"
#include "boot/game_sim.h"
#include "client/in_events.h"
#include "client/snd_public.h"
#include "df_elf.h"
#include "game_menu_art.h"
extern "C" {
#include "g_math.h"
}
#include "g_public.h"
#include "iop/audio_disc.h"
#include "iop/cd.h"
#include "iop/mc.h"
#include "iop/pad.h"
#include "ps2_runtime.h"
#include "qcommon/com_fs.h"
#include "qcommon/com_pack.h"
#include "qcommon/com_public.h"
#include "renderer/r_public.h"
#include "shim.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_presenter.h"
#include "sys/sys_report.h"
#include "sys/sys_tap.h"
#include "sys/sys_telemetry.h"
#include "sys/sys_threads.h"
#include "sys/sys_time.h"
#include "sys/sys_watch.h"
#include "ui/options_store.h"
#include "ui/ui_public.h"
#include "ui/ui_support.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#ifndef __ANDROID__
extern "C" {
#include <shimmy/crash.h>
#include <shimmy/paths.h>
#include <shimmy/uninstall.h>
}
#endif
extern "C" {
#include <shimmy/runtime/url.h>
}

#ifndef __ANDROID__
#include "uninstall.h"
#endif
#ifdef DFS_STANDALONE
#include "standalone.h"
#endif
#ifndef DF_APP_VERSION
#define DF_APP_VERSION "0.1.0-unstable"
#endif

namespace {
/** The id, title and executable name of the program. */
constexpr const char *kGameId = "dutyfree2000";
/** The mask that turns a virtual address of a program segment into a physical one. */
constexpr uint32_t kSegmentPhysMask = 0x1FFFFFFFu;
/** Bytes of stack the boot thread runs on. */
[[maybe_unused]] constexpr size_t kStackBytes = size_t(512) << 20;
/** Bytes of the buffer a crash or path error message is written to. */
[[maybe_unused]] constexpr size_t kErrorBytes = 256;
/** Calls the call trace records before it stops. */
constexpr unsigned long long kCallTraceCalls = 3000000;
} // namespace

#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
namespace {
/** The version of the edition the first table of menu symbols belongs to. */
constexpr const char *kUs20Version = "us-2.0";
/** The level number of the frontend main menu (lv.c, frontmpgPreload). */
constexpr uint32_t kFrontendLevel = 102;
/** The first level number of the menus, the loading screen and the credits. */
constexpr uint32_t kFirstMenuLevel = 100;
/** The level number of the credits. */
constexpr uint32_t kCreditsLevel = 6;
/** The gamestate of a running level (game.c). */
constexpr uint32_t kRunningState = 3;
/** The players, which is also the pauseplayer value when no player has paused. */
constexpr uint32_t kPlayerCount = 4;
/** The tabs of the pause menu of one player. */
constexpr uint32_t kPauseTabCount = 10;
/** Bytes of the tab set of one player. */
constexpr size_t kPauseTabsBytes = 92;
/** The mask of the mode bits of the tab flags. */
constexpr uint32_t kPauseModeMask = 3;
/** The mode of tab flags that makes a tab a root tab. */
constexpr uint32_t kPauseRootMode = 1;
/** The byte offset in a page definition of the flag that says it is the active base page. */
constexpr uint32_t kPageActiveOffset = 20;
/** The byte offset in a page definition of the scheduled replacement. */
constexpr uint32_t kPageScheduledOffset = 24;
/** The entries of the page tree. */
constexpr uint32_t kPageTreeEntries = 16;
/** Bytes of one entry of the page tree. */
constexpr uint32_t kPageTreeEntryBytes = 8;
/** Bytes of the front end record of one player, whose word at kPageActiveOffset counts its pages.
 */
constexpr uint32_t kFrontBytes = 44;
/** The frames the game draws until the first one without its pause menu is on screen: the one it is
 *  at, the one it builds and the two of its double buffer. */
constexpr int kBareFrames = 4;
/** The byte offset inside a page tree entry of the parent page. */
constexpr uint32_t kPageTreeParentOffset = 4;
} // namespace

/** The addresses of the options menu in one edition, from the decomp symbol_addrs.txt. */
struct MenuSymbols {
    uint32_t level, state, pause_player;
    uint32_t front, frontdefs, pages, tree, position, audio_video, page_out;
    uint32_t igmparms, main_setup, prefs, setup, exit_menu;
    uint32_t fonts, sound_start, sound_send, sound_empty, tick;
};
// Decomp symbol_addrs.txt, in the same order as the settings version selector.
static constexpr MenuSymbols menus[] = {
    {0x003ae760, 0x003ae59c, 0x003afe78, 0x003ae7f4, 0x00352da0, 0x01fc01d0, 0x01fc1308,
     0x003aff2c, 0x00353cd8, 0x00230148, 0x01fb3240, 0x0032aad0, 0x0032a980, 0x0032a7d8,
     0x00212ae8, 0x003198a8, 0x00205518, 0x00204950, 0x002049b8, 0x003afc4c},
    {0x003a2a30, 0x003a276c, 0x003a4570, 0x003a2b14, 0x00347b98, 0x01fb88e0, 0x01fb99d8,
     0x003a4624, 0x00348ad0, 0x0022f1c0, 0x01fab940, 0x0031f820, 0x0031f6d0, 0x0031f528,
     0x00212138, 0x0030e0d0, 0x002052b8, 0x002046f0, 0x00204758, 0x003a4354},
    {0x003c89b0, 0x003c87ec, 0x003ca078, 0x003c8a5c, 0x00353138, 0x01fbcc50, 0x01fbdd88,
     0x003ca134, 0x00354070, 0x00230468, 0x01fafcc0, 0x0032ae50, 0x0032ad00, 0x0032ab58,
     0x00212ae8, 0x00319c28, 0x00205518, 0x00204950, 0x002049b8, 0x003c9eb4},
};

/** The index of the edition in the menu symbols. */
static int options_version() {
    if (std::strcmp(game_version(), "eu") == 0) {
        return 2;
    }
    if (std::strcmp(game_version(), "us-1.1") == 0) {
        return 1;
    }
    return 0;
}

/** Tells whether the guest menu addresses are known for the running edition. */
static bool options_supported() {
    return options_version() != 0 || std::strcmp(game_version(), kUs20Version) == 0;
}

/** Reads one value of guest memory at an address. */
template <class T = uint32_t> static T menu_read(uint32_t address) {
    T value;
    std::memcpy(&value, ram_ptr(address), sizeof(value));
    return value;
}

/** Sends the sounds that wait in the queue of the game, which only a running game sends itself, and
 *  empties it so that the game does not send them again. The mixer reads the sound chip once in a
 *  tick, and a held game has none, so it gets a tick here. */
static void send_menu_sounds(const MenuSymbols &v) {
    k_call_guest(v.sound_send, 0);
    k_call_guest(v.sound_empty, 0);
    audio_tick();
}

/** Plays a sound of the game while the menu holds it still. The game refuses a sound it has played
 *  in the same tick, and a held game stays in one tick, so each sound gets a tick number of its own
 *  for as long as it starts. Every machine of a networked match holds the same guest memory, so
 *  there the menu is silent. */
static void play_menu_sound(MenuCue cue) {
    if (dfs::sim::networked()) {
        return;
    }
    const auto &v = menus[options_version()];
    const uint32_t tick = menu_read(v.tick);
    static bool odd = false;
    odd = !odd;
    const uint32_t other = tick - (odd ? 1u : 2u);
    std::memcpy(ram_ptr(v.tick), &other, sizeof other);
    k_call_guest(v.sound_start, static_cast<uint32_t>(cue));
    std::memcpy(ram_ptr(v.tick), &tick, sizeof tick);
    send_menu_sounds(v);
}

/** Tells which options menu the guest shows, if any. */
static OptionsContext guest_options_context() {
    if (!options_supported()) {
        return OptionsContext::Unavailable;
    }
    const auto &v = menus[options_version()];
    // lv.c: 102 is the frontend main menu (frontmpgPreload); 104 is the loading screen.
    if (menu_read(v.level) == kFrontendLevel) {
        return OptionsContext::Main;
    }
    if (menu_read(v.state) == kRunningState && menu_read(v.pause_player) < kPlayerCount) {
        return OptionsContext::Pause;
    }
    return OptionsContext::Unavailable;
}

/** The level the guest has in play, paused or not. Nothing in the menus, at boot and while loading.
 */
static std::optional<uint32_t> guest_level() {
    const auto &v = menus[options_version()];
    const uint32_t level = menu_read(v.level);
    // game.c: active levels use gamestate 3; 6 and 100..105 are menus/loading/credits.
    const bool playable = level < kFirstMenuLevel && level != kCreditsLevel;
    if (menu_read(v.state) != kRunningState || !playable) {
        return std::nullopt;
    }
    return level;
}

/** Tells whether the guest runs a level that is not paused. */
static bool guest_in_gameplay() {
    if (!options_supported()) {
        return false;
    }
    // game.c: an unpaused level has pauseplayer -1.
    return guest_level() && menu_read(menus[options_version()].pause_player) >= kPlayerCount;
}

/** The tab set that menu/ingame.c keeps per player, with a pending replacement per tab. */
struct PauseTabs {
    uint16_t disabled, depth, current, previous, flags, timer;
    uint32_t items[kPauseTabCount], pending[kPauseTabCount];
};
static_assert(sizeof(PauseTabs) == kPauseTabsBytes);

/** Builds the return from the options page of the frontend main menu, or nothing. */
static dfs::renderer::ReturnToParent main_options_page(const MenuSymbols &v) {
    // front.c: only the active base page, with no dialog or scheduled replacement.
    const bool other_page =
        menu_read(v.front) != v.frontdefs || menu_read(v.frontdefs + kPageActiveOffset) != 1;
    if (other_page || menu_read(v.frontdefs + kPageScheduledOffset) ||
        menu_read(v.pages) != v.audio_video) {
        return {};
    }
    // pageSet writes the current definition. pageOut decrements before reading its parent.
    const auto pos = menu_read(v.position);
    if (!pos || pos >= kPageTreeEntries ||
        menu_read(v.tree + pos * kPageTreeEntryBytes + kPageTreeParentOffset) != v.audio_video) {
        return {};
    }
    return [address = v.page_out] { k_call_guest(address, 0); };
}

/** Picks the previous enabled tab as the parent of a root tab, or the tab itself if none is. */
static uint16_t pause_parent_tab(const PauseTabs &tabs, uint16_t tab) {
    uint16_t parent = tabs.previous;
    if (parent < kPauseTabCount && parent != tab && !(tabs.disabled & (1u << parent))) {
        return parent;
    }
    parent = tab;
    do {
        parent = uint16_t((parent + kPauseTabCount - 1) % kPauseTabCount);
    } while (parent != tab && (tabs.disabled & (1u << parent)));
    return parent;
}

/** Builds the return from the setup page of the pause menu, or nothing. */
static dfs::renderer::ReturnToParent pause_options_page(const MenuSymbols &v) {
    const auto player = menu_read(v.pause_player);
    if (player >= kPlayerCount) {
        return {};
    }
    const uint32_t address = v.igmparms + player * static_cast<uint32_t>(sizeof(PauseTabs));
    auto tabs = menu_read<PauseTabs>(address);
    const auto tab = tabs.current;
    if ((tabs.flags & kPauseModeMask) != kPauseRootMode || tab >= kPauseTabCount ||
        tabs.pending[tab]) {
        return {};
    }
    const auto page = tabs.items[tab];
    if (page != v.main_setup && page != v.prefs && page != v.setup) {
        return {};
    }

    // Setup is a root tab. Restore its root and select the previous enabled tab.
    // A pause with no other selectable tab uses the game's normal exit.
    const auto parent = pause_parent_tab(tabs, tab);
    if (parent == tab) {
        return [exit = v.exit_menu, player] { k_call_guest(exit, player); };
    }
    tabs.items[tab] = v.main_setup;
    tabs.depth = 0;
    tabs.current = parent;
    tabs.previous = tab;
    tabs.timer = 0;
    return [address, tabs] {
        std::memcpy(ram_ptr(address), &tabs, sizeof(tabs));
        play_menu_sound(MenuCue::Back);
    };
}

/** The page counts of the players while the pause menu of the game is hidden. */
static std::optional<std::array<uint32_t, kPlayerCount>> g_hidden_pages;

/** Trades the page count of each player for another and gives the ones before. The game neither
 * runs nor draws the pages of a player whose count is zero. */
static std::array<uint32_t, kPlayerCount>
trade_page_counts(const MenuSymbols &v, const std::array<uint32_t, kPlayerCount> &counts) {
    std::array<uint32_t, kPlayerCount> before{};
    for (uint32_t player = 0; player < kPlayerCount; ++player) {
        const uint32_t at = v.frontdefs + player * kFrontBytes + kPageActiveOffset;
        before[player] = menu_read(at);
        std::memcpy(ram_ptr(at), &counts[player], sizeof counts[player]);
    }
    return before;
}

/** Shows the pause menu of the game again. */
static void show_pause_menu(const MenuSymbols &v) {
    if (g_hidden_pages) {
        trade_page_counts(v, *g_hidden_pages);
        g_hidden_pages.reset();
    }
}

/** Says whether the frame on screen is the match without the pause menu of the game, which would
 *  show through the options with its own darkening. The game goes without its menu for a few
 * frames. It counts each frame it draws in its tick number, however often the screen shows one.
 * Every machine of a networked match holds the same guest memory, so there the menu stays. */
static bool bare_match(const MenuSymbols &v) {
    static uint32_t last_tick = 0;
    static int frames = 0;
    if (dfs::sim::networked()) {
        return true;
    }
    const uint32_t tick = menu_read(v.tick);
    if (!g_hidden_pages) {
        g_hidden_pages = trade_page_counts(v, {});
        last_tick = tick;
        frames = 0;
    }
    if (tick != last_tick) {
        last_tick = tick;
        ++frames;
    }
    return frames >= kBareFrames;
}

/** Says whether the options wait for the match alone, so the picture on screen stays till then. */
static bool guest_menu_waits() {
    return g_hidden_pages.has_value();
}

/** Builds the return from the options page the guest shows in a context, or nothing. The game
 * played a sound for the page that opens, so that one is sent before the menu holds the game. */
static dfs::renderer::ReturnToParent guest_options_page(OptionsContext context) {
    const auto &v = menus[options_version()];
    dfs::renderer::ReturnToParent back;
    if (context == OptionsContext::Main) {
        back = main_options_page(v);
    } else if (context == OptionsContext::Pause) {
        back = pause_options_page(v);
        if (back && !bare_match(v)) {
            return {};
        }
    }
    show_pause_menu(v);
    if (back && !dfs::sim::networked()) {
        send_menu_sounds(v);
    }
    return back;
}
#endif

/** Creates the engine over the user folder, or nothing when the host has no such folder. */
static std::shared_ptr<dfs::Engine> open_engine() {
    const auto root = dfs::sys::preferences();
    if (root.empty()) {
        dfs_write_text(stderr, "Settings directory is unavailable\n");
        return nullptr;
    }
    return std::make_shared<dfs::Engine>(root / dfs::user_dir_name);
}

/** Runs the settings file once and installs the diagnostics every shim reads. Fails fast on a bad
 *  file. */
static bool install_diagnostics(const std::shared_ptr<dfs::Engine> &engine) {
    OptionsStore store(engine, {&dfs::sys::audio_output(), dfs::sys::audio_opened()});
    if (const auto error = store.load(); !error.empty()) {
        dfs_write_text(stderr, "%s\n", error.c_str());
        return false;
    }
    dfs::sys::set_diagnostics(diagnostics_of(store.effective()));
    return true;
}

/** Loads the mods of the launch from user/mods of the data folder: the one --mod selects, else
 *  all of them. */
static dfs::ModSet launch_mods(const dfs::Launch &args) {
    auto mods = dfs::load_mods(dfs::sys::preferences() / dfs::user_dir_name / MOTECH_PACK_MODS_DIR,
                               args.mod);
    for (const auto &mod : mods) {
        dfs_write_text(stderr, "boot: mod %s\n", mod.name().c_str());
    }
    return mods;
}

/** Reads the program file and copies its loadable segments into guest memory. */
static std::optional<df::Elf> load_program(const std::string &path, std::span<uint8_t> ram) {
    std::string image;
    if (dfs::sys::read_file(path, image) != dfs::sys::Read::ok) {
        dfs_write_text(stderr, "cannot read %s\n", path.c_str());
        return std::nullopt;
    }
    df::Elf elf(std::vector<uint8_t>(image.begin(), image.end()));
    for (const auto &segment : elf.segments()) {
        if (segment.type != 1) {
            continue;
        }
        uint32_t va = segment.vaddr & kSegmentPhysMask;
        if (va > ram.size() || segment.filesz > ram.size() - va) {
            throw std::runtime_error("Invalid ELF segment");
        }
        std::memcpy(ram.data() + va, image.data() + segment.offset, segment.filesz);
    }
    return elf;
}

/** Starts the pad, the memory card, the graphics and the vector unit. */
static void start_devices(const dfs::sys::Diagnostics &diag) {
    const char *const script = diag.headless ? nullptr : "1";
    pad_init(diag.pad_profile.empty() ? nullptr : diag.pad_profile.c_str(), script);
    if (!mc_set_dir(diag.memory_card_dir.empty() ? nullptr : diag.memory_card_dir.c_str())) {
        throw std::runtime_error(
            "Cannot mount mc0.ps2. Check the image and directory permissions.");
    }
    gs_init();
    vu1_reset(vu1_get());
}

#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
/** The data folder of the edition in play, which holds its program. */
static std::filesystem::path g_data_folder;

/** Says which level the guest runs, if any, and where the lighting data is. A level bears the
 *  number of its background file: bgReset of the decompilation (bg.c) loads bg/levelN/levelN.raw
 *  with N taken from lvlevelnum, which is the address read here. Level 100, the map maker, is built
 *  from tiles and has no such file. */
static std::optional<dfs::renderer::LightSite> guest_light_site() {
    if (!options_supported()) {
        return std::nullopt;
    }
    return dfs::renderer::LightSite{guest_level(), g_data_folder, dfs::sim::networked()};
}

/** Gives the renderer the camera and the room colors of a view of the guest. */
static void heard_room_view(const GameRoomShot &shot) {
    std::vector<dfs::renderer::RoomColor> colors;
    colors.reserve(shot.lights.size());
    for (const GameRoomLight &light : shot.lights) {
        colors.push_back({light.room, {light.scale[0], light.scale[1], light.scale[2]}});
    }
    dfs::renderer::rooms_view(shot.view_projection, colors);
}

/** Marks the world of a view for the renderer. */
static uint64_t mark_world(const GameRoomShot &shot) {
    return dfs::renderer::world_begins(shot.view_projection, shot.near_plane, shot.far_plane);
}

/** Opens the sound, and makes the menu art and the cursors with it so that the first menu opens
 * without a wait. */
static void open_host() {
    audio_host_open();
    game_make_menu_art();
}

/** Gives the guest its view. The view reaches guest memory, so in a match every machine keeps the
 *  one the game was made with. */
static void set_guest_view(float aspect_scale, int fov) {
    if (!dfs::sim::networked()) {
        dfs_viewSet(aspect_scale, fov);
    }
}
#endif

/** Counts this boot and, on the third one, hands the renderer the support screen. A headless or
 *  TestBench run counts none and shows none. */
static void offer_support_screen([[maybe_unused]] const dfs::sys::Diagnostics &diag) {
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    const auto run = support_run(diag.headless, dfs::sys::host_env(SHIMMY_RUNTIME_TESTBENCH_ENV));
    const auto copy = support_on_boot(dfs::sys::preferences() / dfs::user_dir_name, run);
    if (!copy) {
        return;
    }
    auto screen = std::make_unique<SupportScreen>(*copy);
    screen->open_url = [](const char *url) {
#ifdef __ANDROID__
        // The game holds no SDL activity, so its own activity opens the link.
        const bool failed = !dfs::sys::activity_opener()(url);
#else
        const bool failed = shimmy_runtime_open_url(url) == SHIMMY_OPEN_URL_FAILED;
#endif
        if (failed) {
            dfs_write_text(stderr, "DutyFree2000: the browser did not open %s\n", url);
        }
    };
    dfs::renderer::offer_support(std::move(screen));
#endif
}

/** Hands the renderer the guest hooks of the options menu and the support screen of this boot, and
 *  opens the menu headless on request. */
static void configure_renderer([[maybe_unused]] const dfs::sys::Diagnostics &diag,
                               [[maybe_unused]] std::shared_ptr<dfs::Engine> engine,
                               [[maybe_unused]] const std::string &program) {
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    if (diag.headless) {
        dfs::renderer::open_headless();
    }
    g_data_folder = std::filesystem::path(program).parent_path();
    dfs::renderer::use_engine(std::move(engine));
    dfs::renderer::configure({guest_options_context, k_exclude_host_menu_time, options_version(),
                              mc_set_slots, open_host, guest_options_page, guest_in_gameplay,
                              set_guest_view, dfs::sim::apply_bodies, guest_light_site,
                              game_take_menu_wallpaper, game_menu_clouds, dfs::look::late,
                              play_menu_sound, guest_menu_waits});
    game_set_room_hooks({dfs::renderer::rooms_take, heard_room_view, dfs::renderer::rooms_draw,
                         mark_world, dfs::renderer::world_rests});
    offer_support_screen(diag);
#endif
}

/** Sets the region of the console from the settings, and else from the edition of the program. */
static void select_region(const dfs::sys::Diagnostics &diag, const std::string &program) {
    const std::string region =
        diag.region.empty() ? dfs::console_region(std::filesystem::absolute(program)) : diag.region;
    cd_set_region(region.c_str());
}

/** Finds a file of the disc for the guest. */
static GameDiscPlace search_disc(const std::string &path) {
    const auto file = dfs::find_disc_file(path);
    if (!file) {
        throw std::runtime_error("The disc has no " + path);
    }
    return {file->start, file->size};
}

/** Opens the edition beside the program, which needs no disc, or the disc image that a run without
 *  an edition names. False when the disc will not open or is one too many. */
static bool open_disc(const dfs::Launch &args, const dfs::ModSet &mods) {
    const auto folder = std::filesystem::absolute(args.elf).parent_path();
    auto volume = dfs::edition_volume(folder);
    if (!volume && args.disc.empty()) {
        return true;
    }
    if (volume && !args.disc.empty()) {
        dfs_write_text(stderr, "%s has an installed edition, which takes no disc. Leave out %s\n",
                       folder.string().c_str(), args.disc.c_str());
        return false;
    }
    auto files = dfs::host_file_lookup(folder, mods);
    if (volume) {
        cd_mount(std::move(*volume), std::move(files), dfs::open_pack_build(folder, mods));
    } else if (!cd_open(args.disc.c_str(), std::move(files))) {
        dfs_write_text(stderr, "cannot open the disc %s\n", args.disc.c_str());
        return false;
    }
    game_set_disc_search(search_disc);
    return true;
}

/** Applies the call trace and the checkpoint limit of the diagnostics. */
static void apply_run_limits(const dfs::sys::Diagnostics &diag) {
    if (!diag.call_trace.empty()) {
        shim_set_calltrace(diag.call_trace.c_str(), kCallTraceCalls);
    }
    shim_set_limit(diag.checkpoint_limit ? diag.checkpoint_limit : UINT64_MAX);
}

/** Hands the engine what the player did and runs one tick. While the game is paused no guest field
 *  runs, so nothing else would hold the loop back. */
static void run_field(dfs::Engine &engine) {
#ifdef TS_WITH_SDL
    if (dfs::renderer::display_open()) {
        dfs::renderer::pump_input();
    }
#endif
    if (!engine.step()) {
        dfs::sys::sleep_for(dfs::sys::kNtscFieldNs);
    }
    dfs::sim::check();
    // A debug aid: kill -USR1 prints the recent calls. The report takes locks and writes through
    // stdio, so it is written here on the thread of the host and never in the handler.
    if (dfs::sys::take_report_request()) {
        shim_report(stderr);
    }
}

/** Runs the program until it ends. One engine tick is one guest field, and the clock of the guest
 *  paces it. */
static int run_program(dfs::Engine &engine, const game_export_t &game,
                       const dfs::sys::WatchedMemory &ram, uint32_t entry) {
    dfs::sim::start(engine);
    struct SimSession {
        ~SimSession() {
            dfs::sim::stop();
        }
    } simulation;
    if (const int result = game.boot(ram.data(), entry, [&engine] { run_field(engine); })) {
        return result;
    }
    dfs_write_text(stderr, "boot: the program returned from its entry\n");
    sound_log_state("run-end");
    shim_dump_trace("trace-mmio.tsv");
    return 0;
}

/** Opens the engine with the plugins and the cvars of the game and runs the settings file. Nothing
 *  when one of them fails, which has been reported. */
static std::shared_ptr<dfs::Engine> open_game_engine() {
    auto engine = open_engine();
    if (!engine) {
        return nullptr;
    }
    // The mixer names its volumes first, so the options then give them the defaults of the game.
    engine->add_plugin(MOTECH_PLUGIN_AUDIO, "dutyfree2000.audio", audio_plugin(engine->cvars()));
    engine->add_plugin(MOTECH_PLUGIN_INPUT, "dutyfree2000.input", host_input().api());
    engine->add_plugin(MOTECH_PLUGIN_PHYSICS, "dutyfree2000.physics", dfs::bodies::plugin());
    engine->add_plugin(MOTECH_PLUGIN_ANIMATION, "dutyfree2000.animation", dfs::feet::plugin());
    dfs::sim::declare(*engine);
    dfs::demos::declare(*engine);
    return install_diagnostics(engine) ? engine : nullptr;
}

#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
/** Gives the menus the letters of the program and the cursors of the pack it lies in. */
static void offer_menu_art(const df::Elf &elf, const std::string &path) {
    if (!options_supported()) {
        return;
    }
    game_use_menu_art(
        df::level::read_letter_tables(
            [&elf](uint32_t address, uint32_t size) { return elf.view(address, size); },
            menus[options_version()].fonts),
        std::filesystem::absolute(path).parent_path());
}
#endif

/** Boots the program the launch names and returns the exit status. */
static int boot(const dfs::Launch &args) {
    const dfs::sys::ThreadRole role(dfs::sys::kGuestRole);
#if MOTECH_PROFILE
    const dfs::sys::ProfileSession profile(dfs::sys::preferences() / dfs::user_dir_name,
                                           DF_APP_VERSION, dfs::sys::kNtscFieldNs);
#endif
    const auto engine = open_game_engine();
    if (!engine) {
        return 1;
    }
    engine->boot(kGameId, game_mod());
    const auto mods = launch_mods(args);
    const dfs::sys::WatchedMemory ram(PS2_RAM_SIZE);
    const auto elf = load_program(args.elf, ram.bytes());
    if (!elf) {
        return 1;
    }
#ifdef DFS_STANDALONE
    standalone_bind(*elf);
#else
    game_set_body_runner(shim_run_recompiled_body);
#endif
    auto game = GetGameAPI(shim_imports());
    if (!game) {
        throw std::runtime_error("Cannot register guest handlers");
    }
    if (!args.names.empty() && args.names != "-") {
        shim_load_names(args.names.c_str());
    }
    k_init();
    struct KernelSession {
        ~KernelSession() {
            k_shutdown();
        }
    } kernel;
    const dfs::demos::Session demo_session;
    dfs::demos::install(*engine, dfs::sys::preferences() / dfs::user_dir_name, mods);
    const auto &diag = dfs::sys::diagnostics();
    start_devices(diag);
    audio_init(cd_audio_source());
    struct AudioSession {
        ~AudioSession() {
            audio_shutdown();
        }
    } audio;
    configure_renderer(diag, engine, args.elf);
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    offer_menu_art(*elf, args.elf);
#endif
    select_region(diag, args.elf);
    if (!open_disc(args, mods)) {
        return 1;
    }
    apply_run_limits(diag);
    dfs::cast::install(dfs::sys::preferences() / dfs::user_dir_name / dfs::kPacksFolder,
                       ram.data());
    dfs_write_text(stderr, "boot: entry 0x%08x version %s romver %s\n", elf->entry(),
                   game_version(), cd_romver());
    return run_program(*engine, *game, ram, elf->entry());
}

#ifdef __ANDROID__
/** Boots the program from the data folder the Android shell names. */
int android_boot(const std::filesystem::path &directory) {
    std::string program = kGameId;
    return standalone_launch(program.data(), boot, directory);
}
#else
#ifdef DF_HAS_EMBEDDED_ICONS
#include "df_icons.inc"
#endif

/** The accent color of the windows, as red, green and blue bytes. */
static constexpr uint32_t kAccentRgb = 0x2563eb;

/** What an uninstall that keeps the user data keeps: saves, settings and mods. */
static constexpr const char *kPreservedPaths[] = {"memcards",      "mods",        "settings",
                                                  "settings.json", "options.cfg", "user"};

/** Describes the program to the installer, the uninstaller and the crash reporter. */
static const ShimmyGameDescriptor &dutyfree2000_descriptor() {
    static const ShimmyGameDescriptor desc = [] {
        ShimmyGameDescriptor d{};
        d.id = kGameId;
        d.title = "DutyFree2000";
        d.version = DF_APP_VERSION;
        d.executable_name = kGameId;
        d.accent_rgb = kAccentRgb;
#ifdef DF_HAS_EMBEDDED_ICONS
        d.game_icon_png = kDfGameIconPng;
        d.game_icon_png_size = sizeof(kDfGameIconPng);
        d.installer_icon_png = kDfInstallerIconPng;
        d.installer_icon_png_size = sizeof(kDfInstallerIconPng);
#endif
        d.preserved_user_paths = kPreservedPaths;
        d.preserved_user_path_count = std::size(kPreservedPaths);
        d.is_player_image = installer::is_player_image;
        d.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
        d.support_url = "https://ko-fi.com/moalawi";
        return d;
    }();
    return desc;
}

/** Tells whether the command line asks this process to be the crash report helper. */
static bool is_crash_helper_invocation(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (argv[i] && std::strcmp(argv[i], SHIMMY_CRASH_HELPER_FLAG) == 0) {
            return true;
        }
    }
    return false;
}

#ifdef DFS_STANDALONE
/** Launches the standalone boot the arguments selected, or reports their error. */
static int launch_standalone(const StandaloneArgs &args, char *program) {
    if (args.error) {
        dfs_write_text(stderr, "%s\n", args.error_message.c_str());
        return 2;
    }
    StandaloneOptions options{};
    options.disc_path = args.disc_path;
    options.mod = args.mod;
    options.no_dialog = args.no_dialog;
    return standalone_launch(program, boot, options);
}
#endif

/** Starts the crash reporter, then the standalone launch or the command line boot. */
int main(int argc, char **argv) {
    const auto &game = dutyfree2000_descriptor();
    if (int rc = shimmy_uninstall_main(&game, argc, argv); rc >= 0) {
        return rc;
    }

    ShimmyPaths paths{};
    char err[kErrorBytes]{};
    const bool have_paths = shimmy_paths_resolve(&game, &paths, err, sizeof(err)) &&
                            shimmy_paths_ensure(&paths, err, sizeof(err));
#ifdef DFS_STANDALONE
    const StandaloneArgs standalone_args = standalone_parse_args(argc, argv);
#endif
#if defined(TS_WITH_SDL) || defined(_WIN32)
#ifdef DFS_STANDALONE
    const bool headless =
        !is_crash_helper_invocation(argc, argv) &&
        (standalone_args.use_standalone ? (standalone_args.no_dialog || !standalone_has_display())
                                        : argc > 1);
#else
    const bool headless = !is_crash_helper_invocation(argc, argv) && argc > 1;
#endif
#else
    const bool headless = true;
#endif
    ShimmyCrashConfig crash{};
    bool crash_installed = false;
    if (have_paths) {
        crash.desc = &game;
        crash.crash_dir = paths.crash_dir;
        crash.log_path = nullptr;
        crash.present = headless ? SHIMMY_CRASH_PRESENT_NEXT_START : SHIMMY_CRASH_PRESENT_HELPER;
        crash.headless = headless;
        if (int rc = shimmy_crash_helper_main(argc, argv, &crash); rc >= 0) {
            return rc;
        }
        shimmy_crash_check_pending(&crash);
        crash_installed = shimmy_crash_install(&crash, err, sizeof(err));
    }
    struct CrashGuard {
        bool active;
        ~CrashGuard() {
            if (active) {
                shimmy_crash_uninstall();
            }
        }
    } crash_guard{crash_installed};
    dfs::sys::apply_low_end_env_hints();
#ifdef SIGUSR1
    if (!dfs::sys::install_report_signal()) {
        return 1;
    }
#endif
#ifdef DFS_STANDALONE
    if (standalone_args.use_standalone) {
        return launch_standalone(standalone_args, argv[0]);
    }
#endif
    return dfs::run(argc, argv, kStackBytes, boot);
}
#endif
