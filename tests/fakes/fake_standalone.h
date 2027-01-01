// SPDX-License-Identifier: GPL-3.0-or-later
// Everything the standalone launch asks of the engine, the disc reader, the intake window and
// Shimmy, faked for a unit test. A test includes this once, in its only source file.
#pragma once
#include "boot/intake.h"
#include "boot/standalone.h"
#include "editions.h"
#include "fake_host.h"
#include "install.h"
#include "level/cursor_files.h"
#include "level/level_export.h"
#include "level/music_ogg.h"
#include "level/open_export.h"
#include "level/open_pack.h"
#include "qcommon/com_mod.h"
#include "qcommon/com_pack.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include "ui_strings.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <set>
extern "C" {
#include <shimmy/paths.h>
}
#include <string>
#include <vector>

namespace fake {

/** What one boot of the engine was given. */
struct Boot {
    std::filesystem::path folder;
    std::string elf, disc, mod;
    size_t stack = 0;
};

/** The answers of the fakes and the record of what they were asked. */
struct State {
    std::map<std::string, std::string> env;
    std::string messages;
    std::vector<Boot> boots;
    std::string disc_edition = "eu";
    /** The folders whose missing cursor files can be written, and those that were. */
    std::vector<std::filesystem::path> curable, cured;
    /** The folders whose open files were converted again, and why that fails. */
    std::vector<std::filesystem::path> converted;
    std::string convert_error;
    /** The folders with older lighting data, those that got new data, and why that fails. */
    std::set<std::filesystem::path> dim;
    std::vector<std::filesystem::path> relit;
    std::string relight_error;
    std::vector<std::string> extracted;
    /** Why the extraction fails, or empty when it does not. */
    std::string extract_error;
    /** What the player picks, one for each time they are asked. Then they cancel. */
    std::vector<std::filesystem::path> picks;
    size_t asked = 0;
    bool window_fails = false, closes_window = false;
    /** Whether the player closes the screen at the font step or once all is done. */
    bool closes_at_fonts = false, closes_at_end = false;
    /** What the extraction screen was asked to show. */
    std::vector<std::string> screen;
    std::vector<std::string> errors;
    int progress_closed = 0;
    /** The mods that do not load, the failed packs shown, and whether the player goes on. */
    std::set<std::string> broken_mods;
    std::vector<dfs::intake::Failure> shown;
    bool closes_failures = false;
};

/** The one record of the fakes of this test. */
inline State state;

/** Empties the fakes and the fake host. */
inline void reset() {
    state = State{};
    df::host::fake_disk().clear();
}

/** The open file of a made up edition that its list of open files names. */
inline constexpr const char *kTexture = "textures/misc/a.png";

/** Its music track. */
inline constexpr const char *kSong = "audio/music/1001.ogg";

/** Puts the list of the open files of this release into an edition folder. */
inline void put_list(const std::filesystem::path &folder) {
    df::host::fake_disk().put(
        folder / df::level::kDiscListFile,
        R"({"schema": )" + std::to_string(DF_PACK_SCHEMA_VERSION) +
            R"(, "packs": {"MISC.PAK": [{"disc": "a.qpm", "file": "textures/misc/a.png", )"
            R"("note": ""}], "MUSIC": [{"disc": "1001.MSC", "file": "audio/music/1001.ogg", )"
            R"("note": ""}], "ANIM.PAK": [], "BG.PAK": [], "FRONTEND.PAK": [], "OB.PAK": [], )"
            R"("SFX.PAK": [{"disc": "a.vag", "file": "", "note": "empty"}]}})");
}

/** Puts a whole edition folder on the fake host, with the program of the synthetic edition. */
inline void put_edition(const std::filesystem::path &folder, const std::string &boot) {
    auto &disk = df::host::fake_disk();
    const bool europe = boot == "SLES_500.78";
    disk.put(folder / boot, europe ? "eu" : "us-elf");
    disk.put(folder / "pack.json", europe ? "eu" : "us-2.0");
    disk.put(folder / "version.json", "{}");
    put_list(folder);
    disk.put(folder / kTexture, "png");
    disk.put(folder / kSong, "ogg");
    disk.put(folder / "ui/strings/english.json", "text");
    for (const auto &path : df::level::cursor_files()) {
        disk.put(folder / path, "cursor");
    }
}

/** The boot callback of the tests: it answers 40 plus the number of boots. */
inline int boot(const dfs::Launch &args) {
    state.boots.back().elf = args.elf;
    state.boots.back().disc = args.disc;
    state.boots.back().mod = args.mod;
    return 40 + static_cast<int>(state.boots.size());
}

} // namespace fake

namespace dfs {
int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &)) {
    fake::state.boots.push_back({df::host::fake_disk().working, {}, {}, {}, stack_bytes});
    Launch args;
    int at = 1;
    if (std::string_view(argv[at]) == "--mod") {
        args.mod = argv[at + 1];
        at += 2;
    }
    args.elf = argv[at];
    args.disc = argc > at + 2 ? argv[at + 2] : "";
    return boot(args);
}
std::optional<PackManifest> read_pack_manifest(const std::filesystem::path &root) {
    const std::string edition = df::host::fake_disk().text(root / "pack.json");
    if (edition.empty()) {
        return {};
    }
    return PackManifest{"dutyfree2000", edition, "digest"};
}
bool mod_loads(const std::filesystem::path &, const std::string &name) {
    return !fake::state.broken_mods.contains(name);
}
namespace sys {
const char *host_env(const char *name) {
    const auto found = fake::state.env.find(name);
    return found == fake::state.env.end() ? nullptr : found->second.c_str();
}
} // namespace sys
} // namespace dfs

namespace df::level {
std::vector<std::string> export_cursors(const std::filesystem::path &root) {
    auto &curable = fake::state.curable;
    if (std::find(curable.begin(), curable.end(), root) == curable.end()) {
        return {"ob/brick/brick.raw: no such file in OB.PAK"};
    }
    fake::state.cured.push_back(root);
    for (const auto &path : cursor_files()) {
        df::host::fake_disk().put(root / path, "cursor");
    }
    return {};
}
OpenReport export_open_files(const std::filesystem::path &root, const DiscMusic &music) {
    if (!fake::state.convert_error.empty()) {
        throw std::runtime_error(fake::state.convert_error);
    }
    fake::state.converted.push_back(root);
    fake::put_list(root);
    for (const std::string &track : music.tracks) {
        df::host::fake_disk().put(root / "audio/music" / (track + ".ogg"), "ogg");
    }
    return {1, {}, {"textures/bad.qpm: broken"}, {}};
}
bool lighting_is_current(const std::filesystem::path &root) {
    return !fake::state.dim.contains(root);
}
ExportReport export_lighting(const std::filesystem::path &root) {
    if (!fake::state.relight_error.empty()) {
        throw std::ios_base::failure(fake::state.relight_error);
    }
    fake::state.relit.push_back(root);
    fake::state.dim.erase(root);
    return {1, {"level 6: broken"}};
}
} // namespace df::level

namespace installer {
void write_ui_strings(const std::filesystem::path &folder, std::string_view, std::string_view) {
    const auto file = folder / "ui/strings/english.json";
    if (!df::host::fake_disk().has(file)) {
        df::host::fake_disk().put(file, "text");
    }
}
df::level::DiscMusic disc_music(const std::filesystem::path &image) {
    if (df::host::fake_disk().text(image) != "disc") {
        throw std::runtime_error("Invalid disc.");
    }
    return {{"1001"}, {}};
}
std::string validate_disc(const std::filesystem::path &path) {
    const auto extension = path.extension();
    const bool image = extension == ".iso" || extension == ".bin" || extension == ".chd";
    if (!image || !df::host::is_file(path))
        throw std::runtime_error("Cannot read disc image.");
    return fake::state.disc_edition;
}
Extracted extract(const std::filesystem::path &source, const std::filesystem::path &stage,
                  const Progress &progress, const std::string &expected) {
    fake::state.extracted = {source.string(), stage.string(), expected};
    if (progress)
        progress({"PAK/MISC.PAK", 1, 2, 0.5f});
    if (!fake::state.extract_error.empty())
        throw std::runtime_error(fake::state.extract_error);
    fake::put_edition(stage, expected == "eu" ? "SLES_500.78" : "SLUS_200.90");
    return {expected, 3, 4};
}
} // namespace installer

namespace dfs::intake {
std::optional<std::filesystem::path> pick_disc() {
    if (fake::state.window_fails)
        throw std::runtime_error("Cannot open a window.");
    if (fake::state.asked >= fake::state.picks.size())
        return std::nullopt;
    return fake::state.picks[fake::state.asked++];
}
std::optional<std::filesystem::path> fetch_disc() {
    return std::nullopt;
}
bool begin_screen(const std::filesystem::path &, const std::string &edition, const Failure *lost) {
    fake::state.screen.push_back((lost ? "repair " : "begin ") + edition);
    return !fake::state.closes_at_fonts;
}
bool show_progress(const installer::Report &report) {
    fake::state.screen.push_back(report.file);
    return !fake::state.closes_window;
}
bool finish_screen(const installer::Extracted &made, double seconds) {
    fake::state.screen.push_back("finish " + std::to_string(made.assets));
    return seconds >= 0 && !fake::state.closes_at_end;
}
void close_progress() {
    ++fake::state.progress_closed;
}
void show_error(const std::string &message) {
    fake::state.errors.push_back(message);
}
bool show_failures(const std::vector<Failure> &failed) {
    fake::state.shown = failed;
    return !fake::state.closes_failures;
}
} // namespace dfs::intake

extern "C" {
void dfs_write_text(FILE *, const char *format, ...) {
    char text[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    fake::state.messages += text;
}

bool shimmy_paths_binary_dir(char *, size_t) {
    return false;
}
void shimmy_paths_env_current(ShimmyPathEnv *env) {
    *env = ShimmyPathEnv{};
}
bool shimmy_paths_resolve_user_with(const ShimmyGameDescriptor *desc, const char *install_dir,
                                    const char *, const ShimmyPathEnv *env, ShimmyPaths *out,
                                    char *, size_t) {
    *out = ShimmyPaths{};
    const bool portable = df::host::is_file(std::filesystem::path(install_dir) / "portable.txt");
    out->source = portable ? SHIMMY_USER_ROOT_PORTABLE : SHIMMY_USER_ROOT_STANDARD;
    std::snprintf(out->install_dir, sizeof out->install_dir, "%s", install_dir);
    if (portable)
        return true;
    if (!env->xdg_data_home)
        return false;
    std::snprintf(out->user_dir, sizeof out->user_dir, "%s/%s", env->xdg_data_home, desc->id);
    return true;
}
}
