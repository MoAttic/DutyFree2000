// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "qcommon/com_public.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace df {
class Elf;
}

/** The standalone options read from the command line, with the message of a bad one. */
struct StandaloneArgs {
    bool use_standalone = false;
    bool error = false;
    bool no_dialog = false;
    std::filesystem::path disc_path;
    std::string mod;
    std::string error_message;
};

/** What a standalone launch needs, with every environment lookup a caller may replace. */
struct StandaloneOptions {
    std::filesystem::path explicit_dir;
    std::filesystem::path disc_path;
    std::string mod;
    bool no_dialog = false;
    std::optional<std::filesystem::path> exe_dir;
    std::optional<std::string> xdg_data_home;
    std::optional<std::string> xdg_data_dirs;
    std::optional<std::string> home;
    std::optional<std::string> slug;
    std::optional<std::string> disc_env;
    std::optional<bool> has_display;
};

/** The exit status when no disc data is found. A phone also gets it when the game ends before it
 *  starts: the player cancelled, or an essential pack failed. */
inline constexpr int kStoppedExit = 3;

/** Binds the function table to the program: the edition, the executable section and syscalls. */
void standalone_bind(const df::Elf &elf);
/** Reads the standalone options of the command line. The first foreign option ends the read. */
StandaloneArgs standalone_parse_args(int argc, char **argv);
/** Tells whether a display is available to show the setup window on. */
bool standalone_has_display();
/** Lists the folders that may hold the disc data, in the order the search tries them. */
std::vector<std::filesystem::path> standalone_search_dirs(const StandaloneOptions &options);
/** Audits the packs of a folder and boots its edition, or names the data it needs. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      std::filesystem::path directory = {});
/** Audits the packs the search finds and boots. Without any, takes in the data from a disc. */
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      const StandaloneOptions &options);
#ifdef __ANDROID__
/** Boots the program from the data folder the Android shell names. */
int android_boot(const std::filesystem::path &directory);
#endif
