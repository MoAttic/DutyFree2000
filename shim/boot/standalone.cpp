// SPDX-License-Identifier: GPL-3.0-or-later
#include "standalone.h"
#include "host.h"
#include "level/cursor_files.h"
#include "level/level_export.h"
#include "qcommon/com_pack.h"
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
#include "intake.h"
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
/** The exit status when no disc data is found. */
constexpr int kNoDataExit = 3;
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

/** Checks the pack in a folder. One from before the cursors were open files writes them once from
 *  its own copy of the disc packs. */
dfs::PackCheck checked_pack(const fs::path &folder) {
    const std::vector<std::string> required = df::level::cursor_files();
    auto check = dfs::check_pack(folder, required);
    if (check.state != dfs::PackState::MissingAssets) {
        return check;
    }
    try {
        for (const auto &reason : df::level::export_cursors(folder)) {
            dfs_write_text(stderr, "DutyFree2000: no mouse cursor from %s\n", reason.c_str());
        }
    } catch (const std::exception &e) {
        dfs_write_text(stderr, "DutyFree2000: cannot write the mouse cursors: %s\n", e.what());
    }
    return dfs::check_pack(folder, required);
}

/** Replaces the lighting data of an older program with that of this one, once, from the pack's own
 *  copy of the disc packs. A folder that refuses it still boots, and the renderer turns the older
 *  data away. */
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

/** Finds the edition a folder holds a complete install of, or none. */
const Edition *find_bootable(const fs::path &candidate) {
    if (!df::host::is_file(candidate / "disc.bin")) {
        return nullptr;
    }
    for (const auto &edition : editions) {
        if (!df::host::is_file(candidate / edition.boot)) {
            continue;
        }
        // An older or incomplete install never boots. The search moves on and the player is asked
        // to supply the disc again. Saves and settings stay where they are.
        if (auto check = checked_pack(candidate); check.state != dfs::PackState::Ready) {
            dfs_write_text(stderr, "DutyFree2000: %s (%s)\n", dfs::pack_prompt(check.state).c_str(),
                           candidate.string().c_str());
            return nullptr;
        }
        return &edition;
    }
    return nullptr;
}

/** Boots the edition a folder holds. Nothing when the folder holds none. */
std::optional<int> boot_candidate(char *program, int (*boot)(const dfs::Launch &),
                                  const fs::path &candidate) {
    const Edition *edition = find_bootable(candidate);
    if (!edition) {
        return std::nullopt;
    }
    refresh_lighting(candidate);
    if (!df::host::change_dir(candidate)) {
        return 1;
    }
    std::string elf = edition->boot, names = "-", disc = "disc.bin";
    char *args[] = {program, elf.data(), names.data(), disc.data()};
    return dfs::run(int(std::size(args)), args, kStackBytes, boot);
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
    return kNoDataExit;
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

/** Boots the edition an intake extracted, or says it has no boot image. */
int boot_extracted(char *program, int (*boot)(const dfs::Launch &), const fs::path &folder) {
    if (auto rc = boot_candidate(program, boot, folder)) {
        return *rc;
    }
    dfs_write_text(stderr, "DutyFree2000: the disc data in %s has no boot image.\n",
                   folder.string().c_str());
    return 1;
}

/** Takes in the game data from a disc image, then boots the edition it leaves. */
int intake_launch(char *program, int (*boot)(const dfs::Launch &),
                  const StandaloneOptions &options) {
    const DataRoot data = resolve_data_root(options, path_env(options));
    const dfs::intake::Request request{data.path, requested_media(options),
                                       package_data_dirs(options, data), may_show_window(options)};
    const dfs::intake::Result result = dfs::intake::run(request);
    switch (result.status) {
    case dfs::intake::Status::Extracted:
        return boot_extracted(program, boot, result.folder);
    case dfs::intake::Status::Cancelled:
        return 0;
    case dfs::intake::Status::Failed:
        dfs_write_text(stderr, "DutyFree2000: %s\n", result.error.c_str());
        return 1;
    case dfs::intake::Status::NoMedia:
        if (!result.error.empty()) {
            dfs_write_text(stderr, "DutyFree2000: %s\n", result.error.c_str());
        }
        return no_data_exit(data.path);
    }
    return 1;
}
#endif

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

/** How one command line argument relates to the standalone launch. */
enum class Option { Standalone, Foreign, Invalid };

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
    return Option::Foreign;
}
} // namespace

/** Reads the standalone options of the command line. The first foreign option ends the read. */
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
        case Option::Invalid:
            return result;
        case Option::Foreign:
            if (saw_standalone) {
                fail_args(result, "DutyFree2000: unrecognized option " + std::string(arg));
            }
            return result;
        }
    }
    result.use_standalone = saw_standalone;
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

/** Tells whether a data folder holds an edition that boots. */
bool standalone_has_edition(const fs::path &directory) {
    StandaloneOptions options{};
    options.explicit_dir = directory;
    const auto dirs = standalone_search_dirs(options);
    return std::any_of(dirs.begin(), dirs.end(),
                       [](const fs::path &dir) { return find_bootable(dir) != nullptr; });
}

/** Boots the edition in a folder, or names the data it needs when none is there. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &), fs::path dir) {
    StandaloneOptions options{};
    options.explicit_dir = std::move(dir);
    return standalone_launch(program, boot, options);
}

/** Boots the edition the search finds. Without one, takes in the data from a disc image. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      const StandaloneOptions &options) {
    // A disc the player names is extracted even when an edition is ready.
    const bool forced = options.explicit_dir.empty() && !options.disc_path.empty();
    if (!forced) {
        for (const auto &candidate : standalone_search_dirs(options)) {
            if (auto rc = boot_candidate(program, boot, candidate)) {
                return *rc;
            }
        }
    }
#ifndef __ANDROID__
    if (options.explicit_dir.empty()) {
        return intake_launch(program, boot, options);
    }
#endif
    return no_data_exit({});
}
