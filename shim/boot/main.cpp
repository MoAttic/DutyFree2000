// SPDX-License-Identifier: GPL-3.0-or-later
// Headless boot of the recompiled program. See qcommon for launch syntax.
#include "client/snd_public.h"
#include "df_elf.h"
#include "g_math.h"
#include "g_rng.h"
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
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <stdexcept>
#include <vector>
#ifndef __ANDROID__
#include <shimmy/crash.h>
#include <shimmy/paths.h>
#include <shimmy/uninstall.h>
#endif

#ifdef DFS_STANDALONE
#include "standalone.h"
#endif

void shim_load_names(const char *);
void shim_dump_trace(const char *);
void shim_report(FILE *);
#if defined(SIGUSR1) && !defined(__ANDROID__)
static void on_usr1(int) {
    shim_report(stderr);
} // a debug aid: kill -USR1 prints the recent calls of a stuck run
#endif

#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
// Decomp symbol_addrs.txt, in the same order as the settings version selector.
struct MenuSymbols {
    uint32_t level, state, pause_player, fonts;
    uint32_t front, frontdefs, pages, tree, position, audio_video, page_out;
    uint32_t igmparms, main_setup, prefs, setup, exit_menu;
};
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

static int options_version() {
    if (std::strcmp(game_version(), "eu") == 0)
        return 2;
    if (std::strcmp(game_version(), "us-1.1") == 0)
        return 1;
    return 0;
}

template <class T = uint32_t> static T menu_read(uint32_t address) {
    T value;
    std::memcpy(&value, ram_ptr(address), sizeof(value));
    return value;
}

static OptionsContext guest_options_context() {
    if (options_version() == 0 && std::strcmp(game_version(), "us-2.0") != 0)
        return OptionsContext::Unavailable;
    const auto &v = menus[options_version()];
    // lv.c: 102 is the frontend main menu (frontmpgPreload); 104 is the loading screen.
    if (menu_read(v.level) == 102)
        return OptionsContext::Main;
    if (menu_read(v.state) == 3 && menu_read(v.pause_player) < 4)
        return OptionsContext::Pause;
    return OptionsContext::Unavailable;
}

static bool guest_in_gameplay() {
    if (options_version() == 0 && std::strcmp(game_version(), "us-2.0") != 0)
        return false;
    const auto &v = menus[options_version()];
    const uint32_t level = menu_read(v.level);
    const uint32_t state = menu_read(v.state);
    const uint32_t pause = menu_read(v.pause_player);
    // game.c: active levels use gamestate 3 and unpaused pauseplayer (-1); 6 and 100..105 are
    // menus/loading/credits.
    return state == 3 && pause >= 4 && level != 6 && level < 100;
}

static void load_canonical_font(const uint8_t *ram, size_t ram_size) {
    if (options_version() == 0 && std::strcmp(game_version(), "us-2.0") != 0)
        return;
    uint32_t size = 0, lsn = 0;
    if (!cd_find_file("PAK/MISC.PAK", &size, &lsn, nullptr) &&
        !cd_find_file("\\PAK\\MISC.PAK;1", &size, &lsn, nullptr))
        return;
    auto reader = [lsn, size](uint64_t offset, void *dst, size_t len) -> bool {
        if (offset + len > size)
            return false;
        uint8_t *out = static_cast<uint8_t *>(dst);
        std::vector<uint8_t> sector(2048);
        while (len > 0) {
            const uint32_t sec = lsn + uint32_t(offset / 2048);
            const size_t skip = size_t(offset % 2048);
            if (skip == 0 && len >= 2048) {
                const uint32_t count = uint32_t(len / 2048);
                if (cd_read_sectors(sec, count, out) != count)
                    return false;
                const size_t done = size_t(count) * 2048;
                out += done;
                offset += done;
                len -= done;
                continue;
            }
            const size_t chunk = std::min(len, 2048 - skip);
            if (cd_read_sectors(sec, 1, sector.data()) != 1)
                return false;
            std::memcpy(out, sector.data() + skip, chunk);
            out += chunk;
            offset += chunk;
            len -= chunk;
        }
        return true;
    };
    std::vector<uint8_t> qpm;
    if (!dfs::ui::extract_p4ck_entry(reader, size, "textures/misc/font07.qpm", qpm))
        return;
    dfs::ui::GameFont font;
    if (dfs::ui::load_game_font_from_ram(ram, ram_size, menus[options_version()].fonts, 1, qpm,
                                         font))
        dfs::ui::set_game_font(std::move(font));
}

// menu/ingame.c keeps a tab set per player, with a pending replacement per tab.
struct PauseTabs {
    uint16_t disabled, depth, current, previous, flags, timer;
    uint32_t items[10], pending[10];
};
static_assert(sizeof(PauseTabs) == 92);

static dfs::renderer::ReturnToParent guest_options_page(OptionsContext context) {
    const auto &v = menus[options_version()];
    if (context == OptionsContext::Main) {
        // front.c: only the active base page, with no dialog or scheduled replacement.
        if (menu_read(v.front) != v.frontdefs || menu_read(v.frontdefs + 20) != 1 ||
            menu_read(v.frontdefs + 24) || menu_read(v.pages) != v.audio_video)
            return {};
        // pageSet writes the current definition. pageOut decrements before reading its parent.
        const auto pos = menu_read(v.position);
        if (!pos || pos >= 16 || menu_read(v.tree + pos * 8 + 4) != v.audio_video)
            return {};
        return [address = v.page_out] { k_call_guest(address, 0); };
    }
    if (context != OptionsContext::Pause)
        return {};
    const auto player = menu_read(v.pause_player);
    if (player >= 4)
        return {};
    const auto address = v.igmparms + player * sizeof(PauseTabs);
    auto tabs = menu_read<PauseTabs>(address);
    const auto tab = tabs.current;
    if ((tabs.flags & 3) != 1 || tab >= 10 || tabs.pending[tab])
        return {};
    const auto page = tabs.items[tab];
    if (page != v.main_setup && page != v.prefs && page != v.setup)
        return {};

    // Setup is a root tab. Restore its root and select the previous enabled tab.
    // A pause with no other selectable tab uses the game's normal exit.
    auto parent = tabs.previous;
    if (parent >= 10 || parent == tab || (tabs.disabled & (1u << parent))) {
        parent = tab;
        do {
            parent = (parent + 9) % 10;
        } while (parent != tab && (tabs.disabled & (1u << parent)));
    }
    if (parent == tab)
        return [exit = v.exit_menu, player] { k_call_guest(exit, player); };
    tabs.items[tab] = v.main_setup;
    tabs.depth = 0;
    tabs.current = parent;
    tabs.previous = tab;
    tabs.timer = 0;
    return [address, tabs] { std::memcpy(ram_ptr(address), &tabs, sizeof(tabs)); };
}

void k_exclude_host_menu_time(uint64_t ns);
#endif

/** Calls the call trace records before it stops. */
static constexpr unsigned long long kCallTraceCalls = 3000000;

/** Loads settings.json once and installs the diagnostics every shim reads. Fails fast on a bad
 *  file. */
static bool install_diagnostics() {
    const auto root = dfs::sys::preferences();
    if (root.empty()) {
        std::fprintf(stderr, "Settings directory is unavailable\n");
        return false;
    }
    OptionsStore store(root);
    if (const auto error = store.load(); !error.empty()) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    dfs::sys::set_diagnostics(diagnostics_of(store.effective()));
    return true;
}

static int boot(const dfs::Launch &args) {
    if (!install_diagnostics())
        return 1;
    const auto mods_root = dfs::sys::preferences() / dfs::user_dir_name / "mods";
    auto pack = OptionsStore::select_mod(mods_root, args.mod);
    CdModLookup mod;
    if (pack)
        mod = [mounted = std::move(*pack)](std::string_view path) { return mounted.lookup(path); };
    std::string image;
    if (dfs::sys::read_file(args.elf, image) != dfs::sys::Read::ok) {
        std::fprintf(stderr, "cannot read %s\n", args.elf);
        return 1;
    }
    df::Elf elf(std::vector<uint8_t>(image.begin(), image.end()));
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    for (const auto &segment : elf.segments()) {
        if (segment.type != 1)
            continue;
        uint32_t va = segment.vaddr & 0x1FFFFFFFu;
        if (va > ram.size() || segment.filesz > ram.size() - va)
            throw std::runtime_error("Invalid ELF segment");
        std::memcpy(ram.data() + va, image.data() + segment.offset, segment.filesz);
    }
#ifdef DFS_STANDALONE
    standalone_bind(elf);
#endif
    auto game = GetGameAPI(shim_imports());
    if (!game)
        throw std::runtime_error("Cannot register guest handlers");
    if (args.names && std::strcmp(args.names, "-"))
        shim_load_names(args.names);
    k_init();
    struct KernelSession {
        ~KernelSession() {
            k_shutdown();
        }
    } kernel;
    const auto &diag = dfs::sys::diagnostics();
    pad_init(diag.pad_profile.empty() ? nullptr : diag.pad_profile.c_str(),
             diag.headless ? nullptr : "1");
    if (!mc_set_dir(diag.memory_card_dir.empty() ? nullptr : diag.memory_card_dir.c_str()))
        throw std::runtime_error(
            "Cannot mount mc0.ps2. Check the image and directory permissions.");
    gs_init();
    vu1_reset(vu1_get());
    audio_init(cd_audio_source());
    struct AudioSession {
        ~AudioSession() {
            audio_shutdown();
        }
    } audio;
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    if (diag.headless)
        dfs::renderer::open_headless();
    dfs::renderer::configure({guest_options_context, k_exclude_host_menu_time, options_version(),
                              mc_set_slots, [] { audio_host_open(); }, guest_options_page,
                              guest_in_gameplay, dfs_viewSet});
#endif
    if (!diag.region.empty()) {
        cd_set_region(diag.region.c_str());
    } else if (std::strcmp(game_version(), "eu") == 0 ||
               (args.elf && std::strstr(args.elf, "SLES_") != nullptr)) {
        cd_set_region("eu");
    }
    if (args.disc && !cd_open(args.disc, std::move(mod))) {
        std::fprintf(stderr, "cannot open the disc %s\n", args.disc);
        return 1;
    }
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    if (args.disc)
        load_canonical_font(ram.data(), ram.size());
#endif
    // A pinned seed fixes every reseed of the game generator so a run replays the same draws.
    if (diag.rng_pinned)
        game_rng_pin(diag.rng_seed);
    if (!diag.call_trace.empty()) {
        extern void shim_set_calltrace(const char *, unsigned long long);
        shim_set_calltrace(diag.call_trace.c_str(), kCallTraceCalls);
    }
    extern void shim_set_limit(unsigned long long);
    shim_set_limit(diag.checkpoint_limit ? diag.checkpoint_limit : UINT64_MAX);
    std::fprintf(stderr, "boot: entry 0x%08x version %s romver %s\n", elf.entry(), game_version(),
                 cd_romver());
    int result = game->boot(ram.data(), elf.entry());
    if (result)
        return result;
    std::fprintf(stderr, "boot: the program returned from its entry\n");
    sound_log_state("run-end");
    shim_dump_trace("trace-mmio.tsv");
    return 0;
}

#ifdef __ANDROID__
int android_boot(const std::filesystem::path &directory) {
    char program[] = "dutyfree2000";
    return standalone_launch(program, boot, directory);
}
#else
#ifndef DF_APP_VERSION
#define DF_APP_VERSION "0.1.0-unstable"
#endif

#ifdef DF_HAS_EMBEDDED_ICONS
#include "df_icons.inc"
#endif

static const ShimmyGameDescriptor &dutyfree2000_descriptor() {
    static constexpr const char *kPreserved[] = {"memcards",      "mods",        "settings",
                                                 "settings.json", "options.cfg", "user"};
    static const ShimmyGameDescriptor desc = [] {
        ShimmyGameDescriptor d{};
        d.id = "dutyfree2000";
        d.title = "DutyFree2000";
        d.version = DF_APP_VERSION;
        d.executable_name = "dutyfree2000";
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

static bool is_crash_helper_invocation(int argc, char **argv) {
    for (int i = 1; i < argc; ++i)
        if (argv[i] && std::strcmp(argv[i], SHIMMY_CRASH_HELPER_FLAG) == 0)
            return true;
    return false;
}

int main(int argc, char **argv) {
    const auto &game = dutyfree2000_descriptor();
    if (int rc = shimmy_uninstall_main(&game, argc, argv); rc >= 0)
        return rc;

    ShimmyPaths paths{};
    char err[256]{};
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
        if (int rc = shimmy_crash_helper_main(argc, argv, &crash); rc >= 0)
            return rc;
        shimmy_crash_check_pending(&crash);
        crash_installed = shimmy_crash_install(&crash, err, sizeof(err));
    }
    struct CrashGuard {
        bool active;
        ~CrashGuard() {
            if (active)
                shimmy_crash_uninstall();
        }
    } crash_guard{crash_installed};
    dfs::sys::apply_low_end_env_hints();
#ifdef SIGUSR1
    signal(SIGUSR1, on_usr1);
#endif
#ifdef DFS_STANDALONE
    if (standalone_args.use_standalone) {
        if (standalone_args.error) {
            std::fprintf(stderr, "%s\n", standalone_args.error_message.c_str());
            return 2;
        }
        StandaloneOptions options{};
        options.disc_path = standalone_args.disc_path;
        options.no_dialog = standalone_args.no_dialog;
        return standalone_launch(argv[0], boot, options);
    }
#endif
    return dfs::run(argc, argv, 512u << 20, boot);
}
#endif
