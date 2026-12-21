// SPDX-License-Identifier: GPL-3.0-or-later
#include "standalone.h"
#include "df_elf.h"
#include "g_r5900_interp.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "qcommon/com_pack.h"
#include "qcommon/com_sha256.h"
#include "shim.h"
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

#ifndef DF_PACKAGE_SLUG
#define DF_PACKAGE_SLUG "dutyfree2000"
#endif

#ifndef DF_APP_VERSION
#define DF_APP_VERSION "0.1.0-unstable"
#endif

// Only the executable section has callable slots. The three editions share this range.
const uint32_t g_ps2RecompiledFunctionTableBase = 0x200000;
const uint32_t g_ps2RecompiledFunctionTableEnd = 0x300000;
const uint32_t g_ps2RecompiledFunctionTableSlotCount =
    (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) / 4;
game_native_fn g_ps2RecompiledFunctionTable[g_ps2RecompiledFunctionTableSlotCount]{};

namespace {
namespace fs = std::filesystem;

struct Edition {
    const char *id, *digest, *boot;
};
constexpr Edition editions[] = {
#include "editions.inc"
};

template <game_native_fn handler> void sif(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt) {
    handler(ram, ctx, rt);
    ctx->pc = getRegU32(ctx, 31);
}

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

void push_unique(std::vector<fs::path> &out, const fs::path &path) {
    if (path.empty())
        return;
    if (std::find(out.begin(), out.end(), path) == out.end())
        out.push_back(path);
}

void push_with_editions(std::vector<fs::path> &out, const fs::path &root) {
    if (root.empty())
        return;
    push_unique(out, root);
    // packs/<edition_key> is the only place install-manifest.json keeps a pack.
    for (const auto &edition : editions)
        push_unique(out, root / "packs" / edition.id);
}

std::string env_or_empty(const char *name) {
    const char *v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string{};
}

fs::path resolve_exe_dir(const StandaloneOptions &options) {
    if (options.exe_dir.has_value())
        return *options.exe_dir;
#ifdef __ANDROID__
    return {};
#else
    char dir[SHIMMY_PATHS_MAX];
    return shimmy_paths_binary_dir(dir, sizeof dir) ? fs::path(dir) : fs::path{};
#endif
}

std::string resolve_slug(const StandaloneOptions &options) {
    if (options.slug.has_value())
        return *options.slug;
    return DF_PACKAGE_SLUG;
}

#ifndef __ANDROID__
// Shimmy decides where the game keeps its data. A portable.txt beside the binary makes the
// executable folder the root, otherwise it is the per-user data folder.
struct DataRoot {
    fs::path path;
    bool standard = false;
};

DataRoot resolve_data_root(const StandaloneOptions &options, const ShimmyPathEnv &env) {
    const std::string install = resolve_exe_dir(options).string();
    ShimmyGameDescriptor game{};
    game.id = "dutyfree2000";
    ShimmyPaths paths{};
    char error[256]{};
    if (install.empty() || !shimmy_paths_resolve_user_with(&game, install.c_str(), nullptr, &env,
                                                           &paths, error, sizeof error))
        return {};
    return {fs::path(shimmy_firstrun_root(&paths)), paths.source == SHIMMY_USER_ROOT_STANDARD};
}

// The process environment, with the folders a caller of standalone_launch chose instead.
ShimmyPathEnv path_env(const StandaloneOptions &options) {
    ShimmyPathEnv env{};
    shimmy_paths_env_current(&env);
#ifdef _WIN32
    if (options.xdg_data_home.has_value())
        env.local_app_data = options.xdg_data_home->c_str();
#else
    if (options.xdg_data_home.has_value())
        env.xdg_data_home = options.xdg_data_home->c_str();
    if (options.home.has_value())
        env.home = options.home->c_str();
#endif
    return env;
}
#endif

const Edition *find_bootable(const fs::path &candidate) {
    std::error_code error;
    if (!fs::is_regular_file(candidate / "disc.bin", error) || error)
        return nullptr;
    for (const auto &edition : editions) {
        error.clear();
        if (!fs::is_regular_file(candidate / edition.boot, error) || error)
            continue;
        // An older or incomplete install never boots. The search moves on and the player is asked
        // to supply the disc again. Saves and settings stay where they are.
        if (auto check = dfs::check_pack(candidate); check.state != dfs::PackState::Ready) {
            std::fprintf(stderr, "DutyFree2000: %s (%s)\n", dfs::pack_prompt(check.state).c_str(),
                         candidate.string().c_str());
            return nullptr;
        }
        return &edition;
    }
    return nullptr;
}

std::optional<int> boot_candidate(char *program, int (*boot)(const dfs::Launch &),
                                  const fs::path &candidate) {
    const Edition *edition = find_bootable(candidate);
    if (!edition)
        return std::nullopt;
    std::error_code error;
    fs::current_path(candidate, error);
#ifdef _WIN32
    if (error || _putenv_s("TS_WINDOW", "1") || _putenv_s("TS_REALTIME", "1"))
        return 1;
#else
    if (error || setenv("TS_WINDOW", "1", 1) || setenv("TS_REALTIME", "1", 1))
        return 1;
#endif
    std::string elf = edition->boot, names = "-", disc = "disc.bin";
    char *args[] = {program, elf.data(), names.data(), disc.data()};
    return dfs::run(4, args, 512u << 20, boot);
}

int no_data_exit(const fs::path &target) {
    std::string where = !target.empty() ? target.string() : "~/.local/share/dutyfree2000";
    std::fprintf(stderr,
                 "DutyFree2000: no TimeSplitters disc data found.\n"
                 "Place a legally acquired TimeSplitters disc image (.chd, .iso, or .bin) or "
                 "extracted disc files in %s, "
                 "pass --disc <path>, or set DUTYFREE2000_DISC.\n",
                 where.c_str());
    return 3;
}

#ifndef __ANDROID__
template <class Action> bool attempt_cb(char *error, size_t cap, Action action) {
    try {
        action();
        return true;
    } catch (const std::exception &e) {
        if (error && cap > 0)
            std::snprintf(error, cap, "%s", e.what());
        return false;
    }
}

// What Shimmy needs to find, validate and extract a TimeSplitters disc. Shimmy's first run does the
// discovery, the atomic extraction, the saves and the setup window.
struct Game {
    std::array<ShimmyEdition, std::size(installer::versions)> gui_editions{};
    std::vector<std::string> keep_storage;
    std::vector<const char *> keep;
    ShimmyGameDescriptor desc{};

    Game() {
        for (size_t i = 0; i < gui_editions.size(); ++i)
            gui_editions[i] = {installer::versions[i].key, installer::versions[i].name};
        for (auto name : installer::saves) {
            keep_storage.emplace_back(name);
            for (const auto &edition : installer::versions)
                keep_storage.emplace_back(std::string(edition.key) + "/" + name);
        }
        keep.reserve(keep_storage.size());
        for (const auto &p : keep_storage)
            keep.push_back(p.c_str());

        desc.id = "dutyfree2000";
        desc.title = "DutyFree2000";
        desc.version = DF_APP_VERSION;
        desc.executable_name = "dutyfree2000";
        desc.accent_rgb = 0x2563eb;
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
        desc.pack_schema_version = 1;
        desc.preserved_user_paths = keep.data();
        desc.preserved_user_path_count = keep.size();
        desc.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";

        desc.validate_media = [](const char *path, char *key, size_t n, char *label, size_t m,
                                 char *error, size_t cap, void *) {
            return attempt_cb(error, cap, [&] {
                auto id = installer::validate_disc(path ? path : "");
                for (const auto &edition : installer::versions) {
                    if (id == edition.key) {
                        if (key && n > 0)
                            std::snprintf(key, n, "%s", edition.key);
                        if (label && m > 0)
                            std::snprintf(label, m, "%s", edition.name);
                        return;
                    }
                }
                throw std::runtime_error("Unsupported edition. Choose another TimeSplitters disc.");
            });
        };

        desc.extract_media = [](const char *source, const char *stage, const char *edition,
                                ShimmyProgressFn report, void *data, char *error, size_t cap,
                                void *) {
            return attempt_cb(error, cap, [&] {
                fs::path root = fs::path(stage).parent_path();
                if (!edition || !*edition || !root.is_absolute() || root == root.root_path())
                    throw std::runtime_error(
                        "Invalid destination. Choose a folder under your user profile.");
                fs::path target = root / edition;
                if (fs::exists(target) && !installer::directory(target))
                    throw std::runtime_error("Invalid edition folder. Choose another location.");
                std::fprintf(stderr, "DutyFree2000: extracting %s into %s...\n",
                             fs::path(source).filename().string().c_str(), target.string().c_str());
                installer::extract(
                    source, stage,
                    [&](int value, const std::string &step) {
                        if (report)
                            report(value, step.c_str(), data);
                    },
                    edition);
            });
        };
    }
};

// Answers true when a folder holds an edition the game can boot, and names it in ready_dir.
bool assets_ready(const char *, char *ready_dir, size_t cap, void *userdata) {
    const auto &options = *static_cast<const StandaloneOptions *>(userdata);
    for (const auto &candidate : standalone_search_dirs(options)) {
        if (find_bootable(candidate)) {
            std::snprintf(ready_dir, cap, "%s", candidate.string().c_str());
            return true;
        }
    }
    return false;
}

int first_run_launch(char *program, int (*boot)(const dfs::Launch &),
                     const StandaloneOptions &options) {
    Game game;
    const ShimmyPathEnv env = path_env(options);
    const DataRoot data = resolve_data_root(options, env);
    const std::string install = resolve_exe_dir(options).string();

    // An explicit disc always extracts. A disc from the environment is used when nothing is ready.
    std::string media;
    if (!options.disc_path.empty())
        media = options.disc_path.string();
    else
        media =
            options.disc_env.has_value() ? *options.disc_env : env_or_empty("DUTYFREE2000_DISC");

    // A system package may ship its disc data in a folder named after its package slug.
    std::vector<std::string> extra;
#ifndef _WIN32
    const std::string slug = resolve_slug(options);
    if (data.standard && !slug.empty() && slug != "dutyfree2000")
        extra.push_back((data.path.parent_path() / slug).string());
#endif
    std::vector<const char *> extra_dirs;
    for (const auto &dir : extra)
        extra_dirs.push_back(dir.c_str());

    ShimmyFirstRunOptions run{};
    run.install_dir = install.empty() ? nullptr : install.c_str();
    run.env = &env;
    run.media_path = media.empty() ? nullptr : media.c_str();
    run.media_force = !options.disc_path.empty();
    run.extra_scan_dirs = extra_dirs.data();
    run.extra_scan_dir_count = extra_dirs.size();
    run.ready = assets_ready;
    run.ready_userdata = const_cast<StandaloneOptions *>(&options);
    const bool display_ok =
        !options.no_dialog &&
        (options.has_display.has_value() ? *options.has_display : standalone_has_display());
    run.display = display_ok ? SHIMMY_FIRSTRUN_DISPLAY_YES : SHIMMY_FIRSTRUN_DISPLAY_NO;
    run.gui_runner = options.gui_runner;

    ShimmyFirstRunResult result;
    switch (shimmy_firstrun_ensure(&game.desc, &run, &result)) {
    case SHIMMY_FIRSTRUN_READY:
    case SHIMMY_FIRSTRUN_EXTRACTED:
    case SHIMMY_FIRSTRUN_WIZARD:
        if (!result.launch)
            return 0;
        if (auto rc = boot_candidate(program, boot, result.ready_dir))
            return *rc;
        std::fprintf(stderr, "DutyFree2000: the disc data in %s has no boot image.\n",
                     result.ready_dir);
        return 1;
    case SHIMMY_FIRSTRUN_CANCELLED:
        return 0;
    case SHIMMY_FIRSTRUN_NO_MEDIA:
        return no_data_exit(data.path);
    case SHIMMY_FIRSTRUN_ERROR:
        if (!result.root[0])
            return no_data_exit(data.path);
        std::fprintf(stderr, "DutyFree2000: %s\n", result.err);
        return 1;
    }
    return 1;
}
#endif

} // namespace

void standalone_bind(const df::Elf &elf) {
    const auto &image = elf.bytes();
    char hash[65];
    Com_SHA256(image.data(), image.size(), hash);
    const char *version = TS_VERSION;
    for (auto &edition : editions)
        if (!std::strcmp(hash, edition.digest))
            version = edition.id;
    if (!game_promote_select(version))
        throw std::runtime_error("Unknown ELF digest. Select a supported disc.");
    const auto *text = elf.section(".text");
    if (!text || text->addr != g_ps2RecompiledFunctionTableBase ||
        text->size > g_ps2RecompiledFunctionTableEnd - text->addr || text->size % 4)
        throw std::runtime_error("Invalid executable section");
    std::fill_n(g_ps2RecompiledFunctionTable, g_ps2RecompiledFunctionTableSlotCount, nullptr);
    std::fill_n(g_ps2RecompiledFunctionTable, text->size / 4, r5900_interpret);
    auto symbols = elf.symbols();
    for (auto &symbol : symbols) {
        if (symbol.type != 2 || symbol.value < text->addr ||
            symbol.value >= text->addr + text->size)
            continue;
        for (auto &entry : overrides)
            if (symbol.name == entry.name)
                g_ps2RecompiledFunctionTable[(symbol.value - text->addr) / 4] = entry.fn;
    }
    auto range = elf.mdebug_unit_range("klib.s");
    if (!range)
        throw std::runtime_error("Missing kernel symbols");
    for (auto &row : elf.syscalls(*range, symbols))
        if (row.has_num)
            shim_syscall(row.num, row.name);
}

StandaloneArgs standalone_parse_args(int argc, char **argv) {
    StandaloneArgs result{};
    if (argc <= 1) {
        result.use_standalone = true;
        return result;
    }
    bool saw_standalone = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i] ? std::string_view(argv[i]) : std::string_view{};
        if (arg == "--no-dialog") {
            result.no_dialog = true;
            saw_standalone = true;
        } else if (arg == "--disc") {
            saw_standalone = true;
            if (i + 1 >= argc || !argv[i + 1] || !*argv[i + 1]) {
                result.use_standalone = true;
                result.error = true;
                result.error_message =
                    "DutyFree2000: --disc requires a path to a TimeSplitters disc image.";
                return result;
            }
            result.disc_path = argv[++i];
        } else if (arg.starts_with("--disc=")) {
            saw_standalone = true;
            std::string_view value = arg.substr(7);
            if (value.empty()) {
                result.use_standalone = true;
                result.error = true;
                result.error_message =
                    "DutyFree2000: --disc requires a path to a TimeSplitters disc image.";
                return result;
            }
            result.disc_path = fs::path(value);
        } else {
            if (saw_standalone) {
                result.use_standalone = true;
                result.error = true;
                result.error_message = "DutyFree2000: unrecognized option " + std::string(arg);
                return result;
            }
            return result;
        }
    }
    result.use_standalone = saw_standalone;
    return result;
}

bool standalone_has_display() {
#if defined(__ANDROID__)
    return false;
#elif defined(_WIN32)
    return true;
#else
    auto headless_driver = [](const char *v) {
        if (!v || !*v)
            return false;
        std::string_view sv(v);
        return sv == "dummy" || sv == "offscreen";
    };
    if (headless_driver(std::getenv("SDL_VIDEO_DRIVER")) ||
        headless_driver(std::getenv("SDL_VIDEODRIVER")))
        return false;
    const char *wayland = std::getenv("WAYLAND_DISPLAY");
    const char *x11 = std::getenv("DISPLAY");
    return (wayland && *wayland) || (x11 && *x11);
#endif
}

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
    const std::string slug = resolve_slug(options);
    const bool own_slug = !slug.empty() && slug != "dutyfree2000";
    if (data.standard && own_slug)
        push_with_editions(candidates, data.path.parent_path() / slug);

    std::string data_dirs =
        options.xdg_data_dirs.has_value() ? *options.xdg_data_dirs : env_or_empty("XDG_DATA_DIRS");
    if (data_dirs.empty())
        data_dirs = "/usr/local/share:/usr/share";

    size_t start = 0;
    while (start <= data_dirs.size()) {
        size_t colon = data_dirs.find(':', start);
        size_t len = (colon == std::string::npos) ? (data_dirs.size() - start) : (colon - start);
        if (len > 0) {
            fs::path base(data_dirs.substr(start, len));
            if (base.is_absolute()) {
                push_with_editions(candidates, base / "dutyfree2000");
                if (own_slug)
                    push_with_editions(candidates, base / slug);
            }
        }
        if (colon == std::string::npos)
            break;
        start = colon + 1;
    }
#endif
#endif

    return candidates;
}

int standalone_launch(char *program, int (*boot)(const dfs::Launch &), fs::path dir) {
    StandaloneOptions options{};
    options.explicit_dir = std::move(dir);
    return standalone_launch(program, boot, options);
}

int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      const StandaloneOptions &options) {
#ifndef __ANDROID__
    if (options.explicit_dir.empty())
        return first_run_launch(program, boot, options);
#endif
    for (const auto &candidate : standalone_search_dirs(options)) {
        if (auto rc = boot_candidate(program, boot, candidate))
            return *rc;
    }
    return no_data_exit({});
}
