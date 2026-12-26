// SPDX-License-Identifier: GPL-3.0-or-later
#include "standalone.h"
#include "df_elf.h"
#include "g_r5900_interp.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "qcommon/com_pack.h"
extern "C" {
#include "qcommon/com_sha256.h"
}
#include "shim.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include "vu/vu0_lib.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <vector>
extern "C" {
#include <motech/text.h>
}

#ifndef __ANDROID__
#include "editions.h"
#include "install.h"
#include "uninstall.h"
#include <shimmy/firstrun.h>
#include <shimmy/paths.h>
#ifdef DF_HAS_EMBEDDED_ICONS
#include "df_icons.inc"
#endif
#endif

#ifndef DF_APP_VERSION
#define DF_APP_VERSION "0.1.0-unstable"
#endif

namespace {
/** Bytes of one instruction of the guest, and so of one slot of the function table. */
constexpr uint32_t kInstructionBytes = 4;
/** The first and the one past last address of the executable section the function table covers. */
constexpr uint32_t kTableBaseAddress = 0x200000;
constexpr uint32_t kTableEndAddress = 0x300000;
} // namespace

// Only the executable section has callable slots. The three editions share this range.
const uint32_t g_ps2RecompiledFunctionTableBase = kTableBaseAddress;
const uint32_t g_ps2RecompiledFunctionTableEnd = kTableEndAddress;
const uint32_t g_ps2RecompiledFunctionTableSlotCount =
    (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) / kInstructionBytes;
game_native_fn g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

namespace {
namespace fs = std::filesystem;

#ifndef __ANDROID__
/** The id, title and executable name of the program, and the default package slug. */
constexpr const char *kGameId = "dutyfree2000";
#endif
/** The number of the register that holds the return address. */
constexpr int kReturnRegister = 31;
/** The symbol type of a function in the executable symbol table. */
constexpr uint8_t kFunctionSymbol = 2;
/** The characters of a SHA 256 digest in hex, with the end of the string. */
constexpr size_t kSha256HexBytes = 65;
#ifndef __ANDROID__
/** Bytes of the buffer a path error message is written to. */
constexpr size_t kErrorBytes = 256;
/** The color of the accent of the setup window. */
constexpr uint32_t kAccentRgb = 0x2563eb;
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

/** One edition of the game, with the digest of its program and the boot file it names. */
struct Edition {
    const char *id, *digest, *boot;
};
constexpr Edition editions[] = {
#include "editions.inc"
};

/** Runs a native handler in place of a guest function and returns to the caller. */
template <game_native_fn handler> void sif(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    handler(ram, ctx, rt);
    ctx->pc = getRegU32(ctx, kReturnRegister);
}

/** A guest function the shim serves natively, by its symbol name. */
struct Override {
    std::string_view name;
    game_native_fn fn;
};
constexpr Override overrides[] = {
#define SIF(ns, name) {#name, sif<ns::name>},
#include "g_sif.inc"
#undef SIF
    {"sceVu0ApplyMatrix", sif<vu0_lib::sceVu0ApplyMatrix>},
    {"sceVu0MulMatrix", sif<vu0_lib::sceVu0MulMatrix>},
    {"sceVu0OuterProduct", sif<vu0_lib::sceVu0OuterProduct>},
    {"sceVu0InnerProduct", sif<vu0_lib::sceVu0InnerProduct>},
    {"sceVu0Normalize", sif<vu0_lib::sceVu0Normalize>},
    {"sceVu0TransposeMatrix", sif<vu0_lib::sceVu0TransposeMatrix>},
    {"sceVu0InversMatrix", sif<vu0_lib::sceVu0InversMatrix>},
    {"sceVu0DivVector", sif<vu0_lib::sceVu0DivVector>},
    {"sceVu0DivVectorXYZ", sif<vu0_lib::sceVu0DivVectorXYZ>},
    {"sceVu0InterVector", sif<vu0_lib::sceVu0InterVector>},
    {"sceVu0InterVectorXYZ", sif<vu0_lib::sceVu0InterVectorXYZ>},
    {"sceVu0AddVector", sif<vu0_lib::sceVu0AddVector>},
    {"sceVu0SubVector", sif<vu0_lib::sceVu0SubVector>},
    {"sceVu0MulVector", sif<vu0_lib::sceVu0MulVector>},
    {"sceVu0ScaleVector", sif<vu0_lib::sceVu0ScaleVector>},
    {"sceVu0ScaleVectorXYZ", sif<vu0_lib::sceVu0ScaleVectorXYZ>},
    {"sceVu0TransMatrix", sif<vu0_lib::sceVu0TransMatrix>},
    {"sceVu0CopyVector", sif<vu0_lib::sceVu0CopyVector>},
    {"sceVu0CopyVectorXYZ", sif<vu0_lib::sceVu0CopyVectorXYZ>},
    {"sceVu0CopyMatrix", sif<vu0_lib::sceVu0CopyMatrix>},
    {"sceVu0UnitMatrix", sif<vu0_lib::sceVu0UnitMatrix>},
    {"sceVu0FTOI4Vector", sif<vu0_lib::sceVu0FTOI4Vector>},
    {"sceVu0FTOI0Vector", sif<vu0_lib::sceVu0FTOI0Vector>},
    {"sceVu0ITOF4Vector", sif<vu0_lib::sceVu0ITOF4Vector>},
    {"sceVu0ITOF0Vector", sif<vu0_lib::sceVu0ITOF0Vector>},
    {"memcpy", sif<vu0_lib::libc_memcpy>},
    {"memmove", sif<vu0_lib::libc_memmove>},
    {"memset", sif<vu0_lib::libc_memset>},
    {"strcmp", sif<vu0_lib::libc_strcmp>},
    {"strncmp", sif<vu0_lib::libc_strncmp>},
    {"strcpy", sif<vu0_lib::libc_strcpy>},
    {"strncpy", sif<vu0_lib::libc_strncpy>},
    {"strlen", sif<vu0_lib::libc_strlen>},
    {"strchr", sif<vu0_lib::libc_strchr>},
    {"sinf", sif<vu0_lib::libm_sinf>},
    {"cosf", sif<vu0_lib::libm_cosf>},
    {"tanf", sif<vu0_lib::libm_tanf>},
    {"sqrtf", sif<vu0_lib::libm_sqrtf>},
    {"acosf", sif<vu0_lib::libm_acosf>},
    {"asinf", sif<vu0_lib::libm_asinf>},
    {"atan2f", sif<vu0_lib::libm_atan2f>},
    {"atanf", sif<vu0_lib::libm_atanf>},
    {"floorf", sif<vu0_lib::libm_floorf>},
    {"fabsf", sif<vu0_lib::libm_fabsf>},
    {"powf", sif<vu0_lib::libm_powf>},
    {"dpadd", sif<vu0_lib::libgcc_dpadd>},
    {"dpsub", sif<vu0_lib::libgcc_dpsub>},
    {"dpmul", sif<vu0_lib::libgcc_dpmul>},
    {"dpdiv", sif<vu0_lib::libgcc_dpdiv>},
    {"dpcmp", sif<vu0_lib::libgcc_dpcmp>},
    {"litodp", sif<vu0_lib::libgcc_litodp>},
    {"dptoli", sif<vu0_lib::libgcc_dptoli>},
    {"dptoul", sif<vu0_lib::libgcc_dptoul>},
    {"dptofp", sif<vu0_lib::libgcc_dptofp>},
    {"fptodp", sif<vu0_lib::libgcc_fptodp>},
    {"__negdf2", sif<vu0_lib::libgcc_negdf2>},
    {"__floatdidf", sif<vu0_lib::libgcc_floatdidf>},
    {"__fixdfdi", sif<vu0_lib::libgcc_fixdfdi>},
    {"__fixunsdfdi", sif<vu0_lib::libgcc_fixunsdfdi>},
};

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
    return {fs::path(shimmy_firstrun_root(&paths)), paths.source == SHIMMY_USER_ROOT_STANDARD};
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

/** Finds the edition a folder holds a complete install of, or none. */
const Edition *find_bootable(const fs::path &candidate) {
    std::error_code error;
    if (!fs::is_regular_file(candidate / "disc.bin", error) || error) {
        return nullptr;
    }
    for (const auto &edition : editions) {
        error.clear();
        if (!fs::is_regular_file(candidate / edition.boot, error) || error) {
            continue;
        }
        // An older or incomplete install never boots. The search moves on and the player is asked
        // to supply the disc again. Saves and settings stay where they are.
        if (auto check = dfs::check_pack(candidate); check.state != dfs::PackState::Ready) {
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
    std::error_code error;
    fs::current_path(candidate, error);
    if (error) {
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
/** Copies text into a caller buffer when the caller gave one. */
void copy_text(char *out, size_t cap, const char *text) {
    if (out && cap > 0) {
        motech_text_message(out, cap, "%s", text);
    }
}

/** Runs an action and copies the message of an exception it throws into the error buffer. */
template <class Action> bool attempt_cb(char *error, size_t cap, Action action) {
    try {
        action();
        return true;
    } catch (const std::exception &e) {
        copy_text(error, cap, e.what());
        return false;
    }
}

/** Writes the edition key and label of a disc image into the caller buffers, or throws. */
void describe_media(const char *path, char *key, size_t n, char *label, size_t m) {
    auto id = installer::validate_disc(path ? path : "");
    for (const auto &edition : installer::versions) {
        if (id == edition.key) {
            copy_text(key, n, edition.key);
            copy_text(label, m, edition.name);
            return;
        }
    }
    throw std::runtime_error("Unsupported edition. Choose another TimeSplitters disc.");
}

/** Names the folder an edition extracts into and rejects a destination that cannot hold it. */
fs::path extraction_target(const char *stage, const char *edition) {
    fs::path root = fs::path(stage).parent_path();
    const bool unnamed = !edition || !*edition;
    if (unnamed || !root.is_absolute() || root == root.root_path()) {
        throw std::runtime_error("Invalid destination. Choose a folder under your user profile.");
    }
    fs::path target = root / edition;
    if (fs::exists(target) && !installer::directory(target)) {
        throw std::runtime_error("Invalid edition folder. Choose another location.");
    }
    return target;
}

/** Extracts a disc image into the stage folder of an edition and reports progress to Shimmy. */
void extract_media(const char *source, const char *stage, const char *edition,
                   ShimmyProgressFn report, void *data) {
    const fs::path target = extraction_target(stage, edition);
    dfs_write_text(stderr, "DutyFree2000: extracting %s into %s...\n",
                   fs::path(source).filename().string().c_str(), target.string().c_str());
    installer::extract(
        source, stage,
        [&](int value, const std::string &step) {
            if (report) {
                report(value, step.c_str(), data);
            }
        },
        edition);
}

/**
 * What Shimmy needs to find, validate and extract a TimeSplitters disc. Shimmy's first run does the
 * discovery, the atomic extraction, the saves and the setup window.
 */
struct Game {
    std::array<ShimmyEdition, std::size(installer::versions)> gui_editions{};
    std::vector<std::string> keep_storage;
    std::vector<const char *> keep;
    ShimmyGameDescriptor desc{};

    Game() {
        for (size_t i = 0; i < gui_editions.size(); ++i) {
            gui_editions[i] = {installer::versions[i].key, installer::versions[i].name};
        }
        for (auto name : installer::saves) {
            keep_storage.emplace_back(name);
            for (const auto &edition : installer::versions) {
                keep_storage.emplace_back(std::string(edition.key) + "/" + name);
            }
        }
        keep.reserve(keep_storage.size());
        for (const auto &p : keep_storage) {
            keep.push_back(p.c_str());
        }

        desc.id = kGameId;
        desc.title = "DutyFree2000";
        desc.version = DF_APP_VERSION;
        desc.executable_name = kGameId;
        desc.accent_rgb = kAccentRgb;
        desc.media_label = "TimeSplitters disc image";
        desc.media_filter = "*.chd;*.iso;*.bin";
#ifdef DF_HAS_EMBEDDED_ICONS
        desc.installer_icon_png = kDfInstallerIconPng;
        desc.installer_icon_png_size = sizeof(kDfInstallerIconPng);
        desc.game_icon_png = kDfGameIconPng;
        desc.game_icon_png_size = sizeof(kDfGameIconPng);
        desc.title_banner_png = kDfTitleBannerPng;
        desc.title_banner_png_size = sizeof(kDfTitleBannerPng);
#endif
        desc.editions = gui_editions.data();
        desc.edition_count = gui_editions.size();
        desc.pack_schema_version = DF_PACK_SCHEMA_VERSION;
        desc.preserved_user_paths = keep.data();
        desc.preserved_user_path_count = keep.size();
        desc.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";

        desc.validate_media = [](const char *path, char *key, size_t n, char *label, size_t m,
                                 char *error, size_t cap, void *) {
            return attempt_cb(error, cap, [&] { describe_media(path, key, n, label, m); });
        };

        desc.extract_media = [](const char *source, const char *stage, const char *edition,
                                ShimmyProgressFn report, void *data, char *error, size_t cap,
                                void *) {
            return attempt_cb(error, cap,
                              [&] { extract_media(source, stage, edition, report, data); });
        };
    }
};

/** Answers true when a folder holds an edition the game can boot, and names it in ready_dir. */
bool assets_ready(const char *, char *ready_dir, size_t cap, void *userdata) {
    const auto &options = *static_cast<const StandaloneOptions *>(userdata);
    for (const auto &candidate : standalone_search_dirs(options)) {
        if (find_bootable(candidate)) {
            const std::string name = candidate.string();
            if (motech_text_format(ready_dir, cap, "%s", name.c_str()) == MOTECH_OK) {
                return true;
            }
            dfs_write_text(stderr, "DutyFree2000: the data folder name is too long: %s\n",
                           name.c_str());
            return false;
        }
    }
    return false;
}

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
std::vector<std::string> package_data_dirs([[maybe_unused]] const StandaloneOptions &options,
                                           [[maybe_unused]] const DataRoot &data) {
    std::vector<std::string> dirs;
#ifndef _WIN32
    const std::string slug = resolve_slug(options);
    if (data.standard && is_own_slug(slug)) {
        dirs.push_back((data.path.parent_path() / slug).string());
    }
#endif
    return dirs;
}

/** Tells whether the first run may show its window. */
bool first_run_display(const StandaloneOptions &options) {
    if (options.no_dialog) {
        return false;
    }
    return options.has_display.has_value() ? *options.has_display : standalone_has_display();
}

/** Boots the edition the first run left ready, or says it has no boot image. */
int boot_ready(char *program, int (*boot)(const dfs::Launch &),
               const ShimmyFirstRunResult &result) {
    if (!result.launch) {
        return 0;
    }
    if (auto rc = boot_candidate(program, boot, result.ready_dir)) {
        return *rc;
    }
    dfs_write_text(stderr, "DutyFree2000: the disc data in %s has no boot image.\n",
                   result.ready_dir);
    return 1;
}

/** Reports a failed first run, or tells that no disc data exists when it names no root. */
int first_run_error(const ShimmyFirstRunResult &result, const DataRoot &data) {
    if (!result.root[0]) {
        return no_data_exit(data.path);
    }
    dfs_write_text(stderr, "DutyFree2000: %s\n", result.err);
    return 1;
}

/** Finds or extracts the disc data with Shimmy's first run, then boots the edition it leaves. */
int first_run_launch(char *program, int (*boot)(const dfs::Launch &),
                     const StandaloneOptions &options) {
    Game game;
    const ShimmyPathEnv env = path_env(options);
    const DataRoot data = resolve_data_root(options, env);
    const std::string install = resolve_exe_dir(options).string();
    const std::string media = requested_media(options);
    const std::vector<std::string> extra = package_data_dirs(options, data);
    std::vector<const char *> extra_dirs;
    for (const auto &dir : extra) {
        extra_dirs.push_back(dir.c_str());
    }

    ShimmyFirstRunOptions run{};
    run.install_dir = install.empty() ? nullptr : install.c_str();
    run.env = &env;
    run.media_path = media.empty() ? nullptr : media.c_str();
    run.media_force = !options.disc_path.empty();
    run.extra_scan_dirs = extra_dirs.data();
    run.extra_scan_dir_count = extra_dirs.size();
    run.ready = assets_ready;
    run.ready_userdata = const_cast<StandaloneOptions *>(&options);
    run.display =
        first_run_display(options) ? SHIMMY_FIRSTRUN_DISPLAY_YES : SHIMMY_FIRSTRUN_DISPLAY_NO;
    run.gui_runner = options.gui_runner;

    ShimmyFirstRunResult result;
    switch (shimmy_firstrun_ensure(&game.desc, &run, &result)) {
    case SHIMMY_FIRSTRUN_READY:
    case SHIMMY_FIRSTRUN_EXTRACTED:
    case SHIMMY_FIRSTRUN_WIZARD:
        return boot_ready(program, boot, result);
    case SHIMMY_FIRSTRUN_CANCELLED:
        return 0;
    case SHIMMY_FIRSTRUN_NO_MEDIA:
        return no_data_exit(data.path);
    case SHIMMY_FIRSTRUN_ERROR:
        return first_run_error(result, data);
    }
    return 1;
}
#endif

/** Names the edition whose digest matches the program, or the build default. */
const char *edition_of(const df::Elf &elf) {
    const auto &image = elf.bytes();
    char hash[kSha256HexBytes];
    Com_SHA256(image.data(), image.size(), hash);
    const char *version = TS_VERSION;
    for (const auto &edition : editions) {
        if (!std::strcmp(hash, edition.digest)) {
            version = edition.id;
        }
    }
    return version;
}

/** Returns the executable section, or throws when it does not fit the function table. */
const df::ElfSection &executable_section(const df::Elf &elf) {
    const auto *text = elf.section(".text");
    const bool misplaced = !text || text->addr != g_ps2RecompiledFunctionTableBase;
    if (misplaced || text->size > g_ps2RecompiledFunctionTableEnd - text->addr ||
        text->size % kInstructionBytes) {
        throw std::runtime_error("Invalid executable section");
    }
    return *text;
}

/** Fills the function table with the interpreter and the native overrides of named functions. */
void fill_function_table(const df::ElfSection &text, const std::vector<df::ElfSymbol> &symbols) {
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount, nullptr);
    std::fill_n(g_ps2RecompiledFunctionTable, text.size / kInstructionBytes, r5900_interpret);
    for (const auto &symbol : symbols) {
        if (symbol.type != kFunctionSymbol || symbol.value < text.addr ||
            symbol.value >= text.addr + text.size) {
            continue;
        }
        for (const auto &entry : overrides) {
            if (symbol.name == entry.name) {
                g_ps2RecompiledFunctionTable[(symbol.value - text.addr) / kInstructionBytes] =
                    entry.fn;
            }
        }
    }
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

/** Binds the function table to the program: the edition, the executable section and syscalls. */
void standalone_bind(const df::Elf &elf) {
    if (!game_promote_select(edition_of(elf))) {
        throw std::runtime_error("Unknown ELF digest. Select a supported disc.");
    }
    const auto &text = executable_section(elf);
    const auto symbols = elf.symbols();
    fill_function_table(text, symbols);
    k_set_core({r5900_interpret, r5900_resume});
    auto range = elf.mdebug_unit_range("klib.s");
    if (!range) {
        throw std::runtime_error("Missing kernel symbols");
    }
    for (auto &row : elf.syscalls(*range, symbols)) {
        if (row.has_num) {
            shim_syscall(row.num, row.name);
        }
    }
}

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

/** Boots the edition in a folder, or names the data it needs when none is there. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &), fs::path dir) {
    StandaloneOptions options{};
    options.explicit_dir = std::move(dir);
    return standalone_launch(program, boot, options);
}

/** Runs the first run or the search of the options and boots the edition it finds. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      const StandaloneOptions &options) {
#ifndef __ANDROID__
    if (options.explicit_dir.empty()) {
        return first_run_launch(program, boot, options);
    }
#endif
    for (const auto &candidate : standalone_search_dirs(options)) {
        if (auto rc = boot_candidate(program, boot, candidate)) {
            return *rc;
        }
    }
    return no_data_exit({});
}
