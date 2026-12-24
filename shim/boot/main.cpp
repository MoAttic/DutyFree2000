// SPDX-License-Identifier: GPL-3.0-or-later
// Headless boot of the recompiled program. See qcommon for launch syntax.
#include "boot/game_mod.h"
#include "client/in_events.h"
#include "client/snd_public.h"
#include "df_elf.h"
#include "g_math.h"
#include "iop/audio_disc.h"
#include "iop/cd.h"
#include "iop/mc.h"
#include "iop/pad.h"
#include "ps2_runtime.h"
#include "qcommon/com_pack.h"
#include "qcommon/com_public.h"
#include "renderer/r_public.h"
#include "shim.h"
#include "sys/sys_diagnostics.h"
#include "ui/options_store.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <signal.h>
#include <stdexcept>
#include <string>
#include <vector>
#ifndef __ANDROID__
#include <shimmy/crash.h>
#include <shimmy/paths.h>
#include <shimmy/uninstall.h>
#endif

#ifdef DFS_STANDALONE
#include "standalone.h"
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

#if defined(SIGUSR1) && !defined(__ANDROID__)
/** A debug aid: kill -USR1 prints the recent calls of a stuck run. */
static void on_usr1(int) {
    shim_report(stderr);
}
#endif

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
/** Bytes of a disc sector. */
constexpr size_t kSectorBytes = 2048;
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
/** The byte offset inside a page tree entry of the parent page. */
constexpr uint32_t kPageTreeParentOffset = 4;
} // namespace

/** The addresses of the options menu in one edition, from the decomp symbol_addrs.txt. */
struct MenuSymbols {
    uint32_t level, state, pause_player, fonts;
    uint32_t front, frontdefs, pages, tree, position, audio_video, page_out;
    uint32_t igmparms, main_setup, prefs, setup, exit_menu;
};
// Decomp symbol_addrs.txt, in the same order as the settings version selector.
static constexpr MenuSymbols menus[] = {
    {0x003ae760, 0x003ae59c, 0x003afe78, 0x003198a8, 0x003ae7f4, 0x00352da0, 0x01fc01d0, 0x01fc1308,
     0x003aff2c, 0x00353cd8, 0x00230148, 0x01fb3240, 0x0032aad0, 0x0032a980, 0x0032a7d8,
     0x00212ae8},
    {0x003a2a30, 0x003a276c, 0x003a4570, 0x0030e0d0, 0x003a2b14, 0x00347b98, 0x01fb88e0, 0x01fb99d8,
     0x003a4624, 0x00348ad0, 0x0022f1c0, 0x01fab940, 0x0031f820, 0x0031f6d0, 0x0031f528,
     0x00212138},
    {0x003c89b0, 0x003c87ec, 0x003ca078, 0x00319c28, 0x003c8a5c, 0x00353138, 0x01fbcc50, 0x01fbdd88,
     0x003ca134, 0x00354070, 0x00230468, 0x01fafcc0, 0x0032ae50, 0x0032ad00, 0x0032ab58,
     0x00212ae8},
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

/** Tells whether the guest runs a level that is not paused. */
static bool guest_in_gameplay() {
    if (!options_supported()) {
        return false;
    }
    const auto &v = menus[options_version()];
    const uint32_t level = menu_read(v.level);
    const uint32_t state = menu_read(v.state);
    const uint32_t pause = menu_read(v.pause_player);
    // game.c: active levels use gamestate 3 and unpaused pauseplayer (-1); 6 and 100..105 are
    // menus/loading/credits.
    return state == kRunningState && pause >= kPlayerCount && level != kCreditsLevel &&
           level < kFirstMenuLevel;
}

/** Reads len bytes at a byte offset of a disc file whose first sector is lsn. */
static bool read_disc_bytes(uint32_t lsn, uint32_t size, uint64_t offset, void *dst, size_t len) {
    if (offset + len > size) {
        return false;
    }
    uint8_t *out = static_cast<uint8_t *>(dst);
    std::vector<uint8_t> sector(kSectorBytes);
    while (len > 0) {
        const uint32_t sec = lsn + uint32_t(offset / kSectorBytes);
        const size_t skip = size_t(offset % kSectorBytes);
        if (skip == 0 && len >= kSectorBytes) {
            const uint32_t count = uint32_t(len / kSectorBytes);
            if (cd_read_sectors(sec, count, out) != count) {
                return false;
            }
            const size_t done = size_t(count) * kSectorBytes;
            out += done;
            offset += done;
            len -= done;
            continue;
        }
        const size_t chunk = std::min(len, kSectorBytes - skip);
        if (cd_read_sectors(sec, 1, sector.data()) != 1) {
            return false;
        }
        std::memcpy(out, sector.data() + skip, chunk);
        out += chunk;
        offset += chunk;
        len -= chunk;
    }
    return true;
}

/** Loads the canonical menu font from the disc pack into the user interface. */
static void load_canonical_font(const uint8_t *ram, size_t ram_size) {
    if (!options_supported()) {
        return;
    }
    uint32_t size = 0, lsn = 0;
    if (!cd_find_file("PAK/MISC.PAK", &size, &lsn, nullptr) &&
        !cd_find_file("\\PAK\\MISC.PAK;1", &size, &lsn, nullptr)) {
        return;
    }
    auto reader = [lsn, size](uint64_t offset, void *dst, size_t len) {
        return read_disc_bytes(lsn, size, offset, dst, len);
    };
    std::vector<uint8_t> qpm;
    if (!dfs::ui::extract_p4ck_entry(reader, size, "textures/misc/font07.qpm", qpm)) {
        return;
    }
    dfs::ui::GameFont font;
    const dfs::ui::GuestFontTables tables{ram, ram_size, menus[options_version()].fonts};
    if (dfs::ui::load_game_font_from_ram(tables, 1, qpm, font)) {
        dfs::ui::set_game_font(std::move(font));
    }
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
    if (menu_read(v.front) != v.frontdefs || menu_read(v.frontdefs + kPageActiveOffset) != 1 ||
        menu_read(v.frontdefs + kPageScheduledOffset) || menu_read(v.pages) != v.audio_video) {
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
    return [address, tabs] { std::memcpy(ram_ptr(address), &tabs, sizeof(tabs)); };
}

/** Builds the return from the options page the guest shows in a context, or nothing. */
static dfs::renderer::ReturnToParent guest_options_page(OptionsContext context) {
    const auto &v = menus[options_version()];
    if (context == OptionsContext::Main) {
        return main_options_page(v);
    }
    if (context == OptionsContext::Pause) {
        return pause_options_page(v);
    }
    return {};
}
#endif

/** Creates the engine over the user folder, or nothing when the host has no such folder. */
static std::shared_ptr<dfs::Engine> open_engine() {
    const auto root = dfs::sys::preferences();
    if (root.empty()) {
        (void)std::fprintf(stderr, "Settings directory is unavailable\n");
        return nullptr;
    }
    return std::make_shared<dfs::Engine>(root / dfs::user_dir_name);
}

/** Runs the settings file once and installs the diagnostics every shim reads. Fails fast on a bad
 *  file. */
static bool install_diagnostics(const std::shared_ptr<dfs::Engine> &engine) {
    OptionsStore store(engine);
    if (const auto error = store.load(); !error.empty()) {
        (void)std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    dfs::sys::set_diagnostics(diagnostics_of(store.effective()));
    return true;
}

/** Looks up the files of the mod the launch selects, or of none. */
static CdModLookup selected_mod(const dfs::Launch &args) {
    const auto mods_root = dfs::sys::preferences() / dfs::user_dir_name / "mods";
    auto pack = OptionsStore::select_mod(mods_root, args.mod);
    if (!pack) {
        return {};
    }
    return [mounted = std::move(*pack)](std::string_view path) { return mounted.lookup(path); };
}

/** Reads the program file and copies its loadable segments into guest memory. */
static std::optional<df::Elf> load_program(const std::string &path, std::vector<uint8_t> &ram) {
    std::string image;
    if (dfs::sys::read_file(path, image) != dfs::sys::Read::ok) {
        (void)std::fprintf(stderr, "cannot read %s\n", path.c_str());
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
    pad_init(diag.pad_profile.empty() ? nullptr : diag.pad_profile.c_str(),
             diag.headless ? nullptr : "1");
    if (!mc_set_dir(diag.memory_card_dir.empty() ? nullptr : diag.memory_card_dir.c_str())) {
        throw std::runtime_error(
            "Cannot mount mc0.ps2. Check the image and directory permissions.");
    }
    gs_init();
    vu1_reset(vu1_get());
}

/** Hands the renderer the guest hooks of the options menu and opens it headless on request. */
static void configure_renderer([[maybe_unused]] const dfs::sys::Diagnostics &diag,
                               [[maybe_unused]] std::shared_ptr<dfs::Engine> engine) {
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    if (diag.headless) {
        dfs::renderer::open_headless();
    }
    dfs::renderer::use_engine(std::move(engine));
    dfs::renderer::configure({guest_options_context, k_exclude_host_menu_time, options_version(),
                              mc_set_slots, [] { audio_host_open(); }, guest_options_page,
                              guest_in_gameplay, dfs_viewSet});
#endif
}

/** Picks the region of the disc from the settings or the name of the program. */
static void select_region(const dfs::sys::Diagnostics &diag, const std::string &program) {
    if (!diag.region.empty()) {
        cd_set_region(diag.region.c_str());
        return;
    }
    if (std::strcmp(game_version(), "eu") == 0 || program.find("SLES_") != program.npos) {
        cd_set_region("eu");
    }
}

/** Opens the disc image and loads the canonical font from it. False when the disc will not open. */
static bool open_disc([[maybe_unused]] const std::vector<uint8_t> &ram, const dfs::Launch &args,
                      CdModLookup mod) {
    if (args.disc.empty()) {
        return true;
    }
    if (!cd_open(args.disc.c_str(), std::move(mod))) {
        (void)std::fprintf(stderr, "cannot open the disc %s\n", args.disc.c_str());
        return false;
    }
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    load_canonical_font(ram.data(), ram.size());
#endif
    return true;
}

/** Applies the call trace and the checkpoint limit of the diagnostics. */
static void apply_run_limits(const dfs::sys::Diagnostics &diag) {
    if (!diag.call_trace.empty()) {
        shim_set_calltrace(diag.call_trace.c_str(), kCallTraceCalls);
    }
    shim_set_limit(diag.checkpoint_limit ? diag.checkpoint_limit : UINT64_MAX);
}

/** Boots the program the launch names and returns the exit status. */
static int boot(const dfs::Launch &args) {
    const auto engine = open_engine();
    if (!engine) {
        return 1;
    }
    // The mixer names its volumes first, so the options then give them the defaults of the game.
    engine->add_plugin(MOTECH_PLUGIN_AUDIO, "dutyfree2000.audio", audio_plugin(engine->cvars()));
    engine->add_plugin(MOTECH_PLUGIN_INPUT, "dutyfree2000.input", host_input().api());
    if (!install_diagnostics(engine)) {
        return 1;
    }
    engine->boot(kGameId, game_mod());
    CdModLookup mod = selected_mod(args);
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    const auto elf = load_program(args.elf, ram);
    if (!elf) {
        return 1;
    }
#ifdef DFS_STANDALONE
    standalone_bind(*elf);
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
    const auto &diag = dfs::sys::diagnostics();
    start_devices(diag);
    audio_init(cd_audio_source());
    struct AudioSession {
        ~AudioSession() {
            audio_shutdown();
        }
    } audio;
    configure_renderer(diag, engine);
    select_region(diag, args.elf);
    if (!open_disc(ram, args, std::move(mod))) {
        return 1;
    }
    apply_run_limits(diag);
    (void)std::fprintf(stderr, "boot: entry 0x%08x version %s romver %s\n", elf->entry(),
                       game_version(), cd_romver());
    int result = game->boot(ram.data(), elf->entry());
    if (result) {
        return result;
    }
    (void)std::fprintf(stderr, "boot: the program returned from its entry\n");
    sound_log_state("run-end");
    shim_dump_trace("trace-mmio.tsv");
    return 0;
}

#ifdef __ANDROID__
/** Boots the program from the data folder the Android shell names. */
int android_boot(const std::filesystem::path &directory) {
    std::string program = kGameId;
    return standalone_launch(program.data(), boot, directory);
}
#else
#ifndef DF_APP_VERSION
#define DF_APP_VERSION "0.1.0-unstable"
#endif

#ifdef DF_HAS_EMBEDDED_ICONS
#include "df_icons.inc"
#endif

/** Describes the program to the installer, the uninstaller and the crash reporter. */
static const ShimmyGameDescriptor &dutyfree2000_descriptor() {
    static constexpr const char *kPreserved[] = {"memcards",      "mods",        "settings",
                                                 "settings.json", "options.cfg", "user"};
    static const ShimmyGameDescriptor desc = [] {
        ShimmyGameDescriptor d{};
        d.id = kGameId;
        d.title = "DutyFree2000";
        d.version = DF_APP_VERSION;
        d.executable_name = kGameId;
        d.accent_rgb = 0x2563eb;
#ifdef DF_HAS_EMBEDDED_ICONS
        d.game_icon_png = kDfGameIconPng;
        d.game_icon_png_size = sizeof(kDfGameIconPng);
        d.installer_icon_png = kDfInstallerIconPng;
        d.installer_icon_png_size = sizeof(kDfInstallerIconPng);
#endif
        d.preserved_user_paths = kPreserved;
        d.preserved_user_path_count = std::size(kPreserved);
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
        (void)std::fprintf(stderr, "%s\n", args.error_message.c_str());
        return 2;
    }
    StandaloneOptions options{};
    options.disc_path = args.disc_path;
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
    (void)signal(SIGUSR1, on_usr1);
#endif
#ifdef DFS_STANDALONE
    if (standalone_args.use_standalone) {
        return launch_standalone(standalone_args, argv[0]);
    }
#endif
    return dfs::run(argc, argv, kStackBytes, boot);
}
#endif
