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
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

#ifndef __ANDROID__
#include "editions.h"
#include "install.h"
#include "uninstall.h"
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
    for (const auto &edition : editions)
        push_unique(out, root / edition.id);
}

std::string env_or_empty(const char *name) {
    const char *v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string{};
}

fs::path resolve_exe_dir(const StandaloneOptions &options) {
    if (options.exe_dir.has_value())
        return *options.exe_dir;
#ifdef _WIN32
    std::wstring path(32768, 0);
    auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length == path.size())
        return {};
    path.resize(length);
    return fs::path(path).parent_path();
#elif defined(__ANDROID__)
    return {};
#else
    std::error_code error;
    fs::path exe = fs::canonical("/proc/self/exe", error);
    return error ? fs::path{} : exe.parent_path();
#endif
}

std::string resolve_slug(const StandaloneOptions &options) {
    if (options.slug.has_value())
        return *options.slug;
    return DF_PACKAGE_SLUG;
}

fs::path resolve_xdg_data_home(const StandaloneOptions &options) {
#if defined(__ANDROID__)
    (void)options;
    return {};
#elif defined(_WIN32)
    if (options.xdg_data_home.has_value() && !options.xdg_data_home->empty())
        return fs::path(*options.xdg_data_home);
    std::string lad = env_or_empty("LOCALAPPDATA");
    return lad.empty() ? fs::path{} : fs::path(lad);
#else
    std::string xdg =
        options.xdg_data_home.has_value() ? *options.xdg_data_home : env_or_empty("XDG_DATA_HOME");
    if (!xdg.empty())
        return fs::path(xdg);
    std::string home = options.home.has_value() ? *options.home : env_or_empty("HOME");
    if (!home.empty())
        return fs::path(home) / ".local" / "share";
    return {};
#endif
}

fs::path resolve_data_root(const StandaloneOptions &options) {
    fs::path base = resolve_xdg_data_home(options);
    if (base.empty())
        return {};
#ifdef _WIN32
    return base / "DutyFree2000";
#else
    return base / "dutyfree2000";
#endif
}

std::optional<int> try_boot_candidate(char *program, int (*boot)(const dfs::Launch &),
                                      const fs::path &candidate) {
    std::error_code error;
    if (!fs::is_regular_file(candidate / "disc.bin", error) || error)
        return std::nullopt;
    for (const auto &edition : editions) {
        error.clear();
        if (!fs::is_regular_file(candidate / edition.boot, error) || error)
            continue;
        // An older or incomplete install never boots. The search moves on and the player is asked
        // to supply the disc again. Saves and settings stay where they are.
        if (auto check = dfs::check_pack(candidate); check.state != dfs::PackState::Ready) {
            std::fprintf(stderr, "DutyFree2000: %s (%s)\n", dfs::pack_prompt(check.state).c_str(),
                         candidate.string().c_str());
            return std::nullopt;
        }
        fs::current_path(candidate, error);
#ifdef _WIN32
        if (error || _putenv_s("TS_WINDOW", "1") || _putenv_s("TS_REALTIME", "1"))
            return 1;
#else
        if (error || setenv("TS_WINDOW", "1", 1) || setenv("TS_REALTIME", "1", 1))
            return 1;
#endif
        std::string elf = edition.boot, names = "-", disc = "disc.bin";
        char *args[] = {program, elf.data(), names.data(), disc.data()};
        return dfs::run(4, args, 512u << 20, boot);
    }
    return std::nullopt;
}

#ifndef __ANDROID__
unsigned long current_pid() {
#ifdef _WIN32
    return static_cast<unsigned long>(GetCurrentProcessId());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

fs::path create_unique_dir(const fs::path &root, const std::string &prefix) {
    const unsigned long pid = current_pid();
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        std::string name = prefix + "-" + std::to_string(pid);
        if (attempt > 0)
            name += "-" + std::to_string(attempt);
        fs::path path = root / name;
        std::error_code ec;
        if (fs::create_directory(path, ec) && !ec)
            return path;
    }
    throw std::runtime_error("Cannot create staging directory in " + root.string());
}

fs::path extract_disc_atomic(const fs::path &source, const fs::path &data_root) {
    if (data_root.empty())
        throw std::runtime_error("Cannot determine writable user data directory.");
    std::string expected = installer::validate_disc(source);
    fs::create_directories(data_root);
    fs::path stage = create_unique_dir(data_root, ".extracting");
    fs::path backup;
    fs::path destination;
    bool moved_old = false;
    try {
        std::fprintf(stderr, "DutyFree2000: extracting %s into %s...\n",
                     source.filename().string().c_str(), (data_root / expected).string().c_str());
        std::string version = installer::extract(source, stage, {}, expected);
        {
            std::ofstream ver(stage / "version.txt", std::ios::binary);
            ver << DF_APP_VERSION << '\n';
        }
        destination = data_root / version;
        if (fs::exists(destination)) {
            if (!installer::directory(destination))
                throw std::runtime_error("Invalid edition folder: " + destination.string());
            backup = data_root / (".previous-" + version + "-" + std::to_string(current_pid()));
            if (fs::exists(backup))
                throw std::runtime_error("Previous edition folder exists: " + backup.string());
            fs::rename(destination, backup);
            moved_old = true;
            for (auto name : installer::saves) {
                if (fs::exists(backup / name))
                    fs::copy(backup / name, stage / name,
                             fs::copy_options::recursive | fs::copy_options::copy_symlinks);
            }
        }
        fs::rename(stage, destination);
        if (moved_old) {
            std::error_code ignored;
            fs::remove_all(backup, ignored);
        }
        return destination;
    } catch (...) {
        std::error_code ignored;
        if (moved_old && !fs::exists(destination) && fs::exists(backup))
            fs::rename(backup, destination, ignored);
        fs::remove_all(stage, ignored);
        throw;
    }
}

bool has_disc_extension(const fs::path &path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".chd" || ext == ".iso" || ext == ".bin";
}

fs::path find_valid_disc_image(const fs::path &dir) {
    std::error_code ec;
    if (dir.empty() || !fs::is_directory(dir, ec) || ec)
        return {};
    std::vector<fs::path> files;
    for (const auto &entry : fs::directory_iterator(dir, ec)) {
        if (ec)
            break;
        std::error_code file_ec;
        if (!fs::is_regular_file(entry.path(), file_ec) || file_ec)
            continue;
        if (has_disc_extension(entry.path()))
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto &file : files) {
        try {
            (void)installer::validate_disc(file);
            return file;
        } catch (const std::exception &) {
        }
    }
    return {};
}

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

struct FirstRunSetupContext {
    fs::path extracted_dir;
    bool launch_requested = false;
};

int run_first_run_setup(const StandaloneOptions &options, fs::path &extracted_dir) {
#if !defined(DF_HAS_FIRST_RUN_GUI)
    if (!options.gui_runner)
        return 1;
#endif
    std::array<ShimmyEdition, std::size(installer::versions)> gui_editions{};
    for (size_t i = 0; i < gui_editions.size(); ++i)
        gui_editions[i] = {installer::versions[i].key, installer::versions[i].name};

    std::vector<std::string> keep_storage;
    for (auto name : installer::saves) {
        keep_storage.emplace_back(name);
        for (const auto &edition : installer::versions)
            keep_storage.emplace_back(std::string(edition.key) + "/" + name);
    }
    std::vector<const char *> keep;
    keep.reserve(keep_storage.size());
    for (const auto &p : keep_storage)
        keep.push_back(p.c_str());

    FirstRunSetupContext ctx{};
    ShimmyGameDescriptor desc{};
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
    desc.preserved_user_paths = keep.data();
    desc.preserved_user_path_count = keep.size();
    desc.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
    desc.userdata = &ctx;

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
                            ShimmyProgressFn report, void *data, char *error, size_t cap, void *) {
        return attempt_cb(error, cap, [&] {
            fs::path root = fs::path(stage).parent_path();
            if (!edition || !*edition || !root.is_absolute() || root == root.root_path())
                throw std::runtime_error(
                    "Invalid destination. Choose a folder under your user profile.");
            fs::path target = root / edition;
            if (fs::exists(target) && !installer::directory(target))
                throw std::runtime_error("Invalid edition folder. Choose another location.");
            installer::extract(
                source, stage,
                [&](int value, const std::string &step) {
                    if (report)
                        report(value, step.c_str(), data);
                },
                edition);
        });
    };

    // System package runs directly from its installed location without copying the binary into user
    // data.
    desc.install_binary = [](const ShimmyGameDescriptor *, const char *install_dir,
                             const char *edition, char *error, size_t cap, void *data) {
        return attempt_cb(error, cap, [&] {
            if (!install_dir || !*install_dir)
                throw std::runtime_error("Missing destination directory.");
            auto *state = static_cast<FirstRunSetupContext *>(data);
            fs::path dir(install_dir);
            if (edition && *edition)
                dir /= edition;
            state->extracted_dir = dir;
        });
    };

    // System package already ships desktop integration; do not write shortcuts pointing at a
    // non-existent copy.
    desc.register_shortcuts = [](const ShimmyGameDescriptor *, const char *, const char *,
                                 const char *, bool, bool, char *, size_t, void *) { return true; };

    // Boot happens in-process immediately after the setup window closes.
    desc.launch_game = [](const ShimmyGameDescriptor *, const char *, const char *, char *, size_t,
                          void *data) {
        static_cast<FirstRunSetupContext *>(data)->launch_requested = true;
        return true;
    };

    int rc = 1;
    if (options.gui_runner) {
        rc = options.gui_runner(&desc);
    } else {
#ifdef DF_HAS_FIRST_RUN_GUI
        rc = shimmy_run_gui(&desc);
#endif
    }
    if (rc == 0)
        extracted_dir = ctx.extracted_dir;
    return rc;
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
        push_unique(candidates, exe_dir);
        push_with_editions(candidates, exe_dir / "data");
    }

#if !defined(_WIN32) && !defined(__ANDROID__)
    const std::string slug = resolve_slug(options);
    fs::path xdg_home = resolve_xdg_data_home(options);
    if (!xdg_home.empty()) {
        push_with_editions(candidates, xdg_home / "dutyfree2000");
        if (!slug.empty() && slug != "dutyfree2000")
            push_with_editions(candidates, xdg_home / slug);
    }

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
                if (!slug.empty() && slug != "dutyfree2000")
                    push_with_editions(candidates, base / slug);
            }
        }
        if (colon == std::string::npos)
            break;
        start = colon + 1;
    }
#elif defined(_WIN32)
    fs::path data_root = resolve_data_root(options);
    if (!data_root.empty())
        push_with_editions(candidates, data_root);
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
    const fs::path data_root = resolve_data_root(options);

#ifndef __ANDROID__
    if (!options.disc_path.empty()) {
        try {
            fs::path extracted = extract_disc_atomic(options.disc_path, data_root);
            if (auto rc = try_boot_candidate(program, boot, extracted))
                return *rc;
            std::fprintf(stderr, "DutyFree2000: extracted disc in %s is missing a boot image.\n",
                         extracted.string().c_str());
            return 1;
        } catch (const std::exception &e) {
            std::fprintf(stderr, "DutyFree2000: %s\n", e.what());
            return 1;
        }
    }
#endif

    for (const auto &candidate : standalone_search_dirs(options)) {
        if (auto rc = try_boot_candidate(program, boot, candidate))
            return *rc;
    }

#ifndef __ANDROID__
    if (options.explicit_dir.empty()) {
        std::string disc_env =
            options.disc_env.has_value() ? *options.disc_env : env_or_empty("DUTYFREE2000_DISC");
        if (!disc_env.empty()) {
            try {
                fs::path extracted = extract_disc_atomic(fs::path(disc_env), data_root);
                if (auto rc = try_boot_candidate(program, boot, extracted))
                    return *rc;
                std::fprintf(stderr,
                             "DutyFree2000: extracted disc in %s is missing a boot image.\n",
                             extracted.string().c_str());
                return 1;
            } catch (const std::exception &e) {
                std::fprintf(stderr, "DutyFree2000: %s\n", e.what());
                return 1;
            }
        }

        fs::path auto_disc = find_valid_disc_image(data_root);
        if (auto_disc.empty()) {
            const std::string slug = resolve_slug(options);
            fs::path xdg_home = resolve_xdg_data_home(options);
            if (!xdg_home.empty() && !slug.empty() && slug != "dutyfree2000")
                auto_disc = find_valid_disc_image(xdg_home / slug);
        }
        if (!auto_disc.empty()) {
            try {
                fs::path extracted = extract_disc_atomic(auto_disc, data_root);
                if (auto rc = try_boot_candidate(program, boot, extracted))
                    return *rc;
                std::fprintf(stderr,
                             "DutyFree2000: extracted disc in %s is missing a boot image.\n",
                             extracted.string().c_str());
                return 1;
            } catch (const std::exception &e) {
                std::fprintf(stderr, "DutyFree2000: %s\n", e.what());
                return 1;
            }
        }

        const bool display_ok =
            !options.no_dialog &&
            (options.has_display.has_value() ? *options.has_display : standalone_has_display());
        if (display_ok) {
            fs::path extracted;
            int gui_rc = run_first_run_setup(options, extracted);
            if (gui_rc == 0) {
                if (extracted.empty())
                    return 0;
                if (auto rc = try_boot_candidate(program, boot, extracted))
                    return *rc;
                std::fprintf(stderr,
                             "DutyFree2000: extracted disc in %s is missing a boot image.\n",
                             extracted.string().c_str());
                return 1;
            }
        }
    }
#endif

    std::string target = !data_root.empty() ? data_root.string() : "~/.local/share/dutyfree2000";
    std::fprintf(stderr,
                 "DutyFree2000: no TimeSplitters disc data found.\n"
                 "Place a legally acquired TimeSplitters disc image (.chd, .iso, or .bin) or "
                 "extracted disc files in %s, "
                 "pass --disc <path>, or set DUTYFREE2000_DISC.\n",
                 target.c_str());
    return 3;
}
