// SPDX-License-Identifier: GPL-3.0-or-later
#include "standalone.h"
#include "game_packs.h"
#include "host.h"
#include "intake.h"
#include "level/level_export.h"
#include "standalone_editions.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <vector>

#ifndef __ANDROID__
extern "C" {
#include <shimmy/paths.h>
}
#endif

namespace {
namespace fs = std::filesystem;
using dfs::boot::Edition;
using dfs::boot::editions;

#ifndef __ANDROID__
/** The id, title and executable name of the program, and the default package slug. */
constexpr const char *kGameId = "dutyfree2000";
#endif
#ifndef __ANDROID__
/** Bytes of the buffer a path error message is written to. */
constexpr size_t kErrorBytes = 256;
#endif
/** Bytes of stack the boot thread runs on. */
constexpr size_t kStackBytes = size_t(512) << 20;
/** The exit status of a player who closed the game before it started, and of a pack that stops it.
 *  A phone tells both apart from a run of the game, so it gets its own status. */
#ifdef __ANDROID__
constexpr int kCancelledExit = kStoppedExit;
constexpr int kBrokenExit = kStoppedExit;
#else
constexpr int kCancelledExit = 0;
constexpr int kBrokenExit = 1;
#endif
/** A line that tells the player one thing. */
constexpr const char *kMessageLine = "DutyFree2000: %s\n";
/** The prefix of the command line option that carries its disc path. */
constexpr std::string_view kDiscEquals = "--disc=";
/** The message of a disc option with no path. */
constexpr const char *kDiscNeedsPath =
    "DutyFree2000: --disc requires a path to a TimeSplitters disc image.";

/** Adds a path to a list unless it is empty or already there. */
void push_unique(std::vector<fs::path> &out, const fs::path &path) {
    if (path.empty()) {
        return;
    }
    if (std::find(out.begin(), out.end(), path) == out.end()) {
        out.push_back(path);
    }
}

/** Adds a root and the folder of every edition under its packs folder. */
void push_with_editions(std::vector<fs::path> &out, const fs::path &root) {
    if (root.empty()) {
        return;
    }
    push_unique(out, root);
    // packs/<edition_key> is the only place install-manifest.json keeps a pack.
    for (const auto &edition : editions) {
        push_unique(out, root / "packs" / edition.id);
    }
}

#ifndef __ANDROID__
/** Reads an environment variable, or an empty string when it is unset or empty. */
std::string env_or_empty(const char *name) {
    const char *v = dfs::sys::host_env(name);
    return (v && *v) ? std::string(v) : std::string{};
}
#endif

/** Finds the folder of the executable, which the options may name instead. */
fs::path resolve_exe_dir(const StandaloneOptions &options) {
    if (options.exe_dir.has_value()) {
        return *options.exe_dir;
    }
#ifdef __ANDROID__
    return {};
#else
    char dir[SHIMMY_PATHS_MAX];
    return shimmy_paths_binary_dir(dir, sizeof dir) ? fs::path(dir) : fs::path{};
#endif
}

#if !defined(__ANDROID__) && !defined(_WIN32)
/** The package slug, which names the folders a system package ships its data in. */
#ifdef DF_PACKAGE_SLUG
constexpr const char *kPackageSlug = DF_PACKAGE_SLUG;
#else
constexpr const char *kPackageSlug = kGameId;
#endif

/** Finds the package slug, which the options may name instead. */
std::string resolve_slug(const StandaloneOptions &options) {
    if (options.slug.has_value()) {
        return *options.slug;
    }
    return kPackageSlug;
}

/** Tells whether a slug names a package other than the game itself. */
bool is_own_slug(const std::string &slug) {
    return !slug.empty() && slug != kGameId;
}
#endif

#ifndef __ANDROID__
/**
 * Where Shimmy decides the game keeps its data. A portable.txt beside the binary makes the
 * executable folder the root, otherwise it is the per-user data folder.
 */
struct DataRoot {
    fs::path path;
    bool standard = false;
};

/** Asks Shimmy for the data root of the game. Empty when it cannot be resolved. */
DataRoot resolve_data_root(const StandaloneOptions &options, const ShimmyPathEnv &env) {
    const std::string install = resolve_exe_dir(options).string();
    ShimmyGameDescriptor game{};
    game.id = kGameId;
    ShimmyPaths paths{};
    char error[kErrorBytes]{};
    if (install.empty() || !shimmy_paths_resolve_user_with(&game, install.c_str(), nullptr, &env,
                                                           &paths, error, sizeof error)) {
        return {};
    }
    const bool portable = paths.source == SHIMMY_USER_ROOT_PORTABLE;
    return {fs::path(portable ? paths.install_dir : paths.user_dir),
            paths.source == SHIMMY_USER_ROOT_STANDARD};
}

/** The process environment, with the folders a caller of standalone_launch chose instead. */
ShimmyPathEnv path_env(const StandaloneOptions &options) {
    ShimmyPathEnv env{};
    shimmy_paths_env_current(&env);
#ifdef _WIN32
    if (options.xdg_data_home.has_value())
        env.local_app_data = options.xdg_data_home->c_str();
#else
    if (options.xdg_data_home.has_value()) {
        env.xdg_data_home = options.xdg_data_home->c_str();
    }
    if (options.home.has_value()) {
        env.home = options.home->c_str();
    }
#endif
    return env;
}

#ifndef _WIN32
/** Adds the game folders under one entry of the XDG data directory list when it is absolute. */
void push_xdg_base(std::vector<fs::path> &out, const std::string &entry, const std::string &slug) {
    const fs::path base(entry);
    if (!base.is_absolute()) {
        return;
    }
    push_with_editions(out, base / kGameId);
    if (is_own_slug(slug)) {
        push_with_editions(out, base / slug);
    }
}

/** Adds the game folders under every entry of a colon separated XDG data directory list. */
void push_xdg_dirs(std::vector<fs::path> &out, const std::string &data_dirs,
                   const std::string &slug) {
    size_t start = 0;
    while (start <= data_dirs.size()) {
        const size_t colon = data_dirs.find(':', start);
        const size_t end = colon == std::string::npos ? data_dirs.size() : colon;
        if (end > start) {
            push_xdg_base(out, data_dirs.substr(start, end - start), slug);
        }
        if (colon == std::string::npos) {
            break;
        }
        start = colon + 1;
    }
}

/** Adds the folder of the package slug and the folders of the system data directories. */
void push_system_dirs(std::vector<fs::path> &out, const StandaloneOptions &options,
                      const DataRoot &data) {
    const std::string slug = resolve_slug(options);
    if (data.standard && is_own_slug(slug)) {
        push_with_editions(out, data.path.parent_path() / slug);
    }
    std::string data_dirs =
        options.xdg_data_dirs.has_value() ? *options.xdg_data_dirs : env_or_empty("XDG_DATA_DIRS");
    if (data_dirs.empty()) {
        data_dirs = "/usr/local/share:/usr/share";
    }
    push_xdg_dirs(out, data_dirs, slug);
}
#endif
#endif

/** Replaces the lighting data of an older program with that of this one, once, from the files of
 * the pack itself. A folder that refuses it still boots, and the renderer turns the older data
 * away. */
void refresh_lighting(const fs::path &folder) {
    try {
        if (df::level::lighting_is_current(folder)) {
            return;
        }
        dfs_write_text(stderr, "DutyFree2000: replacing older lighting data in %s...\n",
                       folder.string().c_str());
        for (const auto &reason : df::level::export_lighting(folder).refused) {
            dfs_write_text(stderr, "DutyFree2000: no lighting data for %s\n", reason.c_str());
        }
    } catch (const std::exception &e) {
        dfs_write_text(stderr, "DutyFree2000: cannot replace the lighting data: %s\n", e.what());
    }
}

/** Boots the edition the audit chose, with the mod the command line selects or none. */
int boot_folder(char *program, int (*boot)(const dfs::Launch &), const std::string &mod,
                const dfs::boot::PackStart &start) {
    refresh_lighting(start.folder);
    if (!df::host::change_dir(start.folder)) {
        return 1;
    }
    std::string elf = start.boot, name = mod;
    char flag[] = "--mod";
    std::vector<char *> args{program};
    if (!name.empty()) {
        args.insert(args.end(), {flag, name.data()});
    }
    args.push_back(elf.data());
    return dfs::run(int(args.size()), args.data(), kStackBytes, boot);
}

/** Tells the player where to put the disc data and returns the exit status for no data. */
int no_data_exit(const fs::path &target) {
    std::string where = !target.empty() ? target.string() : "~/.local/share/dutyfree2000";
    dfs_write_text(stderr,
                   "DutyFree2000: no TimeSplitters disc data found.\n"
                   "Place a legally acquired TimeSplitters disc image (.chd, .iso, or .bin) or "
                   "extracted disc files in %s, "
                   "pass --disc <path>, or set DUTYFREE2000_DISC.\n",
                   where.c_str());
    return kStoppedExit;
}

#ifndef __ANDROID__
/**
 * Names the disc image to extract. An explicit disc always extracts. A disc from the environment is
 * used when nothing is ready.
 */
std::string requested_media(const StandaloneOptions &options) {
    if (!options.disc_path.empty()) {
        return options.disc_path.string();
    }
    return options.disc_env.has_value() ? *options.disc_env : env_or_empty("DUTYFREE2000_DISC");
}

/** Names the folder a system package may ship its disc data in, which its package slug names. */
std::vector<fs::path> package_data_dirs([[maybe_unused]] const StandaloneOptions &options,
                                        [[maybe_unused]] const DataRoot &data) {
    std::vector<fs::path> dirs;
#ifndef _WIN32
    const std::string slug = resolve_slug(options);
    if (data.standard && is_own_slug(slug)) {
        dirs.push_back(data.path.parent_path() / slug);
    }
#endif
    return dirs;
}

/** Tells whether the intake may show its window. */
bool may_show_window(const StandaloneOptions &options) {
    if (options.no_dialog) {
        return false;
    }
    return options.has_display.has_value() ? *options.has_display : standalone_has_display();
}
#endif

/** What the intake of one launch works from. */
dfs::intake::Request intake_request(const StandaloneOptions &options) {
    dfs::intake::Request request;
    request.root = options.explicit_dir;
#ifdef __ANDROID__
    // The picked disc is copied here, and the copy stays.
    request.scan_dirs = {options.explicit_dir / "media"};
    request.display = true;
    request.pick_after_failure = true;
#else
    if (request.root.empty()) {
        const DataRoot data = resolve_data_root(options, path_env(options));
        request.root = data.path;
        request.scan_dirs = package_data_dirs(options, data);
    }
    request.disc = requested_media(options);
    request.display = may_show_window(options);
#endif
    request.remembered = dfs::boot::remembered_disc(request.root);
    return request;
}

/** Says what the failed packs lack and, with a window, waits for a press. False ends the game. */
bool goes_on(const dfs::intake::Request &request, const dfs::boot::PackStart &start) {
    for (const auto &failure : start.failed) {
        for (const auto &line : dfs::intake::describe(failure)) {
            dfs_write_text(stderr, kMessageLine, line.c_str());
        }
    }
    const bool stops = start.verdict == MOTECH_PACK_EXIT;
    if (start.failed.empty() || !request.display) {
        return !stops;
    }
    try {
        return dfs::intake::show_failures(start.failed) && !stops;
    } catch (const std::exception &e) {
        // The lines above already say what failed, so a window that does not open changes nothing.
        dfs_write_text(stderr, kMessageLine, e.what());
        return !stops;
    }
}

/** Boots what the audit found whole, or ends on what it found broken. */
int boot_audited(char *program, int (*boot)(const dfs::Launch &), const std::string &mod,
                 const dfs::intake::Request &request, const dfs::boot::PackStart &start) {
    if (start.cancelled) {
        return kCancelledExit;
    }
    if (!goes_on(request, start)) {
        return start.verdict == MOTECH_PACK_EXIT ? kBrokenExit : kCancelledExit;
    }
    dfs::boot::remember_packs(request.root, start.disc);
    return boot_folder(program, boot, mod, start);
}

/** Takes in the game data from a disc image, then boots the edition it leaves. */
int intake_launch(char *program, int (*boot)(const dfs::Launch &), const std::string &mod,
                  const dfs::intake::Request &request) {
    const dfs::intake::Result result = dfs::intake::run(request);
    switch (result.status) {
    case dfs::intake::Status::Extracted: {
        dfs::boot::remember_packs(request.root, result.disc);
        const auto start = dfs::boot::audit_packs({{result.folder}, request});
        if (start.verdict == MOTECH_PACK_FIRST_START) {
            dfs_write_text(stderr, "DutyFree2000: the disc data in %s has no boot image.\n",
                           result.folder.string().c_str());
            return 1;
        }
        return boot_audited(program, boot, mod, request, start);
    }
    case dfs::intake::Status::Cancelled:
        return kCancelledExit;
    case dfs::intake::Status::Failed:
        dfs_write_text(stderr, kMessageLine, result.error.c_str());
        return kBrokenExit;
    case dfs::intake::Status::NoMedia:
        if (!result.error.empty()) {
            dfs_write_text(stderr, kMessageLine, result.error.c_str());
        }
        return no_data_exit(request.root);
    }
    return 1;
}

/** Marks the arguments as a standalone launch with an error. */
void fail_args(StandaloneArgs &result, std::string message) {
    result.use_standalone = true;
    result.error = true;
    result.error_message = std::move(message);
}

/** Reads the disc path that follows --disc as the next argument. False when it is missing. */
bool take_disc_argument(int argc, char **argv, int &i, StandaloneArgs &result) {
    if (i + 1 >= argc || !argv[i + 1] || !*argv[i + 1]) {
        fail_args(result, kDiscNeedsPath);
        return false;
    }
    result.disc_path = argv[++i];
    return true;
}

/** Reads the disc path of a --disc=path argument. False when it is empty. */
bool take_disc_value(std::string_view value, StandaloneArgs &result) {
    if (value.empty()) {
        fail_args(result, kDiscNeedsPath);
        return false;
    }
    result.disc_path = fs::path(value);
    return true;
}

/** Reads the name that follows --mod. False when it is missing or a mod is already named. */
bool take_mod_argument(int argc, char **argv, int &i, StandaloneArgs &result) {
    const bool named = i + 1 < argc && argv[i + 1] && *argv[i + 1];
    if (!named || !result.mod.empty()) {
        fail_args(result, "DutyFree2000: --mod takes the name of one mod.");
        return false;
    }
    result.mod = argv[++i];
    return true;
}

/** How one command line argument relates to the standalone launch. */
enum class Option { Standalone, Mod, Foreign, Invalid };

/** Reads one argument and says whether it is a standalone option, another one, or a bad one. */
Option parse_option(std::string_view arg, int argc, char **argv, int &i, StandaloneArgs &result) {
    if (arg == "--no-dialog") {
        result.no_dialog = true;
        return Option::Standalone;
    }
    if (arg == "--disc") {
        return take_disc_argument(argc, argv, i, result) ? Option::Standalone : Option::Invalid;
    }
    if (arg.starts_with(kDiscEquals)) {
        return take_disc_value(arg.substr(kDiscEquals.size()), result) ? Option::Standalone
                                                                       : Option::Invalid;
    }
    if (arg == "--mod") {
        return take_mod_argument(argc, argv, i, result) ? Option::Mod : Option::Invalid;
    }
    return Option::Foreign;
}
} // namespace

/** Reads the standalone options of the command line. The first foreign option ends the read. A
 *  --mod alone goes with the standalone launch and with a launch that names a program. */
StandaloneArgs standalone_parse_args(int argc, char **argv) {
    StandaloneArgs result{};
    if (argc <= 1) {
        result.use_standalone = true;
        return result;
    }
    bool saw_standalone = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i] ? std::string_view(argv[i]) : std::string_view{};
        switch (parse_option(arg, argc, argv, i, result)) {
        case Option::Standalone:
            saw_standalone = true;
            break;
        case Option::Mod:
            break;
        case Option::Invalid:
            return result;
        case Option::Foreign:
            if (saw_standalone) {
                fail_args(result, "DutyFree2000: unrecognized option " + std::string(arg));
            }
            return result;
        }
    }
    result.use_standalone = saw_standalone || !result.mod.empty();
    return result;
}

/** Tells whether a display is available to show the setup window on. */
bool standalone_has_display() {
#if defined(__ANDROID__)
    return false;
#elif defined(_WIN32)
    return true;
#else
    auto headless_driver = [](const char *v) {
        if (!v || !*v) {
            return false;
        }
        std::string_view sv(v);
        return sv == "dummy" || sv == "offscreen";
    };
    if (headless_driver(dfs::sys::host_env("SDL_VIDEO_DRIVER")) ||
        headless_driver(dfs::sys::host_env("SDL_VIDEODRIVER"))) {
        return false;
    }
    const char *wayland = dfs::sys::host_env("WAYLAND_DISPLAY");
    const char *x11 = dfs::sys::host_env("DISPLAY");
    const bool has_wayland = wayland && *wayland;
    const bool has_x11 = x11 && *x11;
    return has_wayland || has_x11;
#endif
}

/** Lists the folders that may hold the disc data, in the order the search tries them. */
std::vector<fs::path> standalone_search_dirs(const StandaloneOptions &options) {
    std::vector<fs::path> candidates;
    if (!options.explicit_dir.empty()) {
        push_with_editions(candidates, options.explicit_dir);
        return candidates;
    }

    fs::path exe_dir = resolve_exe_dir(options);
    if (!exe_dir.empty()) {
        push_with_editions(candidates, exe_dir);
        push_with_editions(candidates, exe_dir / "data");
    }

#ifndef __ANDROID__
    const DataRoot data = resolve_data_root(options, path_env(options));
    push_with_editions(candidates, data.path);

#ifndef _WIN32
    push_system_dirs(candidates, options, data);
#endif
#endif

    return candidates;
}

/** Audits the packs of a folder and boots its edition, or names the data it needs. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &), fs::path dir) {
    StandaloneOptions options{};
    options.explicit_dir = std::move(dir);
    return standalone_launch(program, boot, options);
}

/** Audits the packs the search finds and boots. Without any, takes in the data from a disc. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      const StandaloneOptions &options) {
    const dfs::intake::Request request = intake_request(options);
    // A disc the player names is extracted even when an edition is ready.
    if (options.explicit_dir.empty() && !options.disc_path.empty()) {
        return intake_launch(program, boot, options.mod, request);
    }
    const auto start = dfs::boot::audit_packs({standalone_search_dirs(options), request});
    if (start.verdict != MOTECH_PACK_FIRST_START || start.cancelled) {
        return boot_audited(program, boot, options.mod, request, start);
    }
#ifndef __ANDROID__
    // A caller that names a folder with no edition is told, and no dialog opens.
    if (!options.explicit_dir.empty()) {
        return no_data_exit({});
    }
#endif
    return intake_launch(program, boot, options.mod, request);
}
