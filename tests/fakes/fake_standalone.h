// SPDX-License-Identifier: GPL-3.0-or-later
// Everything shim/boot/standalone.cpp asks of the engine and of Shimmy, faked for a unit test. A
// test includes this once, in its only source file.
#pragma once
#include "boot/standalone.h"
#include "editions.h"
#include "fake_host.h"
#include "install.h"
#include "qcommon/com_pack.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <shimmy/firstrun.h>
#include <shimmy/paths.h>
#include <string>
#include <vector>

namespace fake {

/** What one boot of the engine was given. */
struct Boot {
    std::filesystem::path folder;
    std::string elf, disc;
    size_t stack = 0;
};

/** The first run options Shimmy was handed, copied while they were alive. */
struct FirstRun {
    int calls = 0;
    std::string install_dir, media, xdg_data_home, home;
    bool media_force = false;
    std::vector<std::string> extra_dirs;
    ShimmyFirstRunDisplay display = SHIMMY_FIRSTRUN_DISPLAY_AUTO;
    ShimmyFirstRunGuiFn gui_runner = nullptr;
};

/** The answers of the fakes and the record of what they were asked. */
struct State {
    std::map<std::string, std::string> env;
    std::string messages;
    std::vector<Boot> boots;
    std::map<std::filesystem::path, dfs::PackState> packs;
    FirstRun run;
    /** Answers a first run, with the descriptor and the options still alive. */
    std::function<ShimmyFirstRunStatus(const ShimmyGameDescriptor &, const ShimmyFirstRunOptions &,
                                       ShimmyFirstRunResult &)>
        first_run;
    std::string disc_edition = "eu";
    std::vector<std::string> extracted;
};

/** The one record of the fakes of this test. */
inline State state;

/** Empties the fakes and the fake host. */
inline void reset() {
    state = State{};
    df::host::fake_disk().clear();
}

/** Puts a bootable edition folder on the fake host. */
inline void put_edition(const std::filesystem::path &folder, const std::string &boot) {
    df::host::fake_disk().put(folder / "disc.bin", "disc");
    df::host::fake_disk().put(folder / boot, "program");
}

/** The boot callback of the tests: it answers 40 plus the number of boots. */
inline int boot(const dfs::Launch &args) {
    state.boots.back().elf = args.elf;
    state.boots.back().disc = args.disc;
    return 40 + static_cast<int>(state.boots.size());
}

} // namespace fake

namespace dfs {
int run(int argc, char **argv, size_t stack_bytes, int (*boot)(const Launch &)) {
    fake::state.boots.push_back({df::host::fake_disk().working, {}, {}, stack_bytes});
    Launch args;
    if (argc == 4) {
        args.elf = argv[1];
        args.disc = argv[3];
    }
    return boot(args);
}
PackCheck check_pack(const std::filesystem::path &root, const std::vector<std::string> &) {
    PackCheck check;
    const auto found = fake::state.packs.find(root);
    check.state = found == fake::state.packs.end() ? PackState::Ready : found->second;
    return check;
}
std::string pack_prompt(PackState state) {
    return state == PackState::NeedsDisc ? "needs the disc" : "missing assets";
}
namespace sys {
const char *host_env(const char *name) {
    const auto found = fake::state.env.find(name);
    return found == fake::state.env.end() ? nullptr : found->second.c_str();
}
} // namespace sys
} // namespace dfs

namespace installer {
std::string validate_disc(const std::filesystem::path &path) {
    if (!df::host::is_file(path))
        throw std::runtime_error("Cannot read disc image.");
    return fake::state.disc_edition;
}
std::string extract(const std::filesystem::path &source, const std::filesystem::path &stage,
                    const Progress &progress, const std::string &expected) {
    fake::state.extracted = {source.string(), stage.string(), expected};
    if (progress)
        progress(50, "Extracting game files");
    return expected;
}
} // namespace installer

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
const char *shimmy_firstrun_root(const ShimmyPaths *paths) {
    return paths->source == SHIMMY_USER_ROOT_PORTABLE ? paths->install_dir : paths->user_dir;
}
ShimmyFirstRunStatus shimmy_firstrun_ensure(const ShimmyGameDescriptor *desc,
                                            const ShimmyFirstRunOptions *opts,
                                            ShimmyFirstRunResult *result) {
    const auto text = [](const char *value) { return std::string(value ? value : ""); };
    fake::FirstRun &run = fake::state.run;
    ++run.calls;
    run.install_dir = text(opts->install_dir);
    run.media = text(opts->media_path);
    run.media_force = opts->media_force;
    run.xdg_data_home = text(opts->env->xdg_data_home);
    run.home = text(opts->env->home);
    run.extra_dirs.assign(opts->extra_scan_dirs,
                          opts->extra_scan_dirs + opts->extra_scan_dir_count);
    run.display = opts->display;
    run.gui_runner = opts->gui_runner;
    *result = ShimmyFirstRunResult{};
    return fake::state.first_run ? fake::state.first_run(*desc, *opts, *result)
                                 : SHIMMY_FIRSTRUN_CANCELLED;
}
}
