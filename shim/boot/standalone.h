// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "qcommon/com_public.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#ifndef __ANDROID__
#include <shimmy/shimmy.h>
#endif

namespace df { class Elf; }

struct StandaloneArgs {
    bool use_standalone = false;
    bool error = false;
    bool no_dialog = false;
    std::filesystem::path disc_path;
    std::string error_message;
};

struct StandaloneOptions {
    std::filesystem::path explicit_dir;
    std::filesystem::path disc_path;
    bool no_dialog = false;
    std::optional<std::filesystem::path> exe_dir;
    std::optional<std::string> xdg_data_home;
    std::optional<std::string> xdg_data_dirs;
    std::optional<std::string> home;
    std::optional<std::string> slug;
    std::optional<std::string> disc_env;
    std::optional<bool> has_display;
#ifndef __ANDROID__
    int (*gui_runner)(const ShimmyGameDescriptor *desc) = nullptr;
#endif
};

void standalone_bind(const df::Elf &elf);
StandaloneArgs standalone_parse_args(int argc, char **argv);
bool standalone_has_display();
std::vector<std::filesystem::path> standalone_search_dirs(const StandaloneOptions &options);
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      std::filesystem::path directory = {});
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      const StandaloneOptions &options);
#ifdef __ANDROID__
int android_boot(const std::filesystem::path &directory);
#endif
