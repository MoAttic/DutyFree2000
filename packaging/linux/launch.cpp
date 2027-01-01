// SPDX-License-Identifier: GPL-3.0-or-later
#include "launch.h"
#include "../native/host.h"
#include "launch_process.h"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

#ifndef DF_PACKAGE_SLUG
#define DF_PACKAGE_SLUG "dutyfree2000"
#endif

namespace {

/** A refusal of the launcher, with the text it prints. */
struct Refusal {
    std::string message;
};

/** The exit status of a refused launch. */
constexpr int kRefusedExit = 2;

fs::path expand_home(const std::string &raw) {
    if (!raw.empty() && raw[0] == '~' && (raw.size() == 1 || raw[1] == '/')) {
        const char *home = df::process::env("HOME");
        if (home && *home) {
            return fs::path(home) / raw.substr(raw.size() > 1 ? 2 : 1);
        }
    }
    return fs::path(raw);
}

void print_help() {
    std::cout
        << "usage: " << DF_PACKAGE_SLUG << " [--help] [--mod name] [directory] [disc]\n\n"
        << "Launch DutyFree2000 from an installed system package or a local build directory.\n\n"
        << "options of the installed game:\n"
        << "  --mod name  use only that mod of user/mods (default: all of them)\n\n"
        << "positional arguments:\n"
        << "  directory  version directory from df_tool build\n"
        << "  disc       disc image (defaults to user/disc.bin)\n";
}

[[noreturn]] void usage_error(const std::string &msg) {
    throw Refusal{msg};
}

/** Prints a refusal and returns its exit status. */
int refused(const std::string &msg) {
    std::cerr << DF_PACKAGE_SLUG << ": error: " << msg << "\n";
    return kRefusedExit;
}

fs::path resolve_system_binary() {
    if (const char *override_bin = df::process::env("DUTYFREE2000_BIN");
        override_bin && *override_bin) {
        return fs::path(override_bin);
    }
    if (const fs::path self = df::process::self_path(); !self.empty()) {
        fs::path sibling = self.parent_path() / DF_PACKAGE_SLUG;
        if (df::host::is_file(sibling) && df::process::executable(sibling)) {
            return sibling;
        }
    }
    fs::path system_bin = fs::path("/usr/games") / DF_PACKAGE_SLUG;
    if (df::host::is_file(system_bin) && df::process::executable(system_bin)) {
        return system_bin;
    }
    return {};
}

[[noreturn]] void exec_system_binary(const fs::path &binary, int argc, char **argv) {
    if (const char *home = df::process::env("HOME"); home && *home) {
        fs::path root(home);
        if (!df::process::set_env("XDG_CONFIG_HOME", (root / ".config").string()) ||
            !df::process::set_env("XDG_DATA_HOME", (root / ".local/share").string())) {
            usage_error("Cannot set the user directories");
        }
    }
    const std::string target = binary.string();
    std::vector<std::string> command{target};
    command.insert(command.end(), argv + std::min(argc, 1), argv + argc);
    df::process::exec(std::move(command));
    usage_error("Failed to launch " + target);
}

/** True when the arguments are those of the installed game and not of a version directory. */
bool wants_system_binary(const std::vector<std::string> &args) {
    if (args.empty()) {
        return true;
    }
    const std::string_view first = args.front();
    return first == "--no-dialog" || first == "--disc" || first.starts_with("--disc=") ||
           first == "--mod";
}

/** True when an argument asks for the help. */
bool wants_help(const std::vector<std::string> &args) {
    return std::any_of(args.begin(), args.end(),
                       [](const std::string &a) { return a == "-h" || a == "--help"; });
}

/** The positional arguments. */
std::vector<std::string> positionals(const std::vector<std::string> &args) {
    std::vector<std::string> pos;
    for (const std::string &a : args) {
        if (!a.empty() && a[0] == '-') {
            usage_error("unrecognized option " + a);
        }
        pos.push_back(a);
    }
    if (pos.size() > 2) {
        usage_error("too many arguments");
    }
    return pos;
}

/** Asks for one value on the terminal and exits when none is given. */
std::string prompt(const char *question, const char *missing) {
    std::cout << question << std::flush;
    std::string answer;
    if (!std::getline(std::cin, answer) || answer.empty()) {
        usage_error(missing);
    }
    return answer;
}

/** The disc image named on the command line, the one in the user folder, or the one asked for. */
fs::path disc_image(const std::vector<std::string> &pos, const fs::path &user) {
    if (pos.size() >= 2) {
        return fs::weakly_canonical(fs::absolute(expand_home(pos[1])));
    }
    fs::path disc = user / "disc.bin";
    if (df::host::is_file(disc)) {
        return disc;
    }
    return fs::weakly_canonical(
        fs::absolute(expand_home(prompt("Disc image: ", "Missing disc image."))));
}

/** Runs the program of a version directory from df_tool build. */
[[noreturn]] void launch_version(const std::vector<std::string> &pos) {
    const std::string dir_arg =
        pos.empty() ? prompt("Version directory from df_tool build: ", "Missing version directory.")
                    : pos[0];
    fs::path root = fs::weakly_canonical(fs::absolute(expand_home(dir_arg)));
    fs::path user = root / "user";
    fs::path build = root / "build";

    if (!df::host::is_file(user / "version.json")) {
        usage_error("Missing " + (user / "version.json").string() +
                    ". Check the version directory.");
    }
    nlohmann::json vjson = nlohmann::json::parse(*df::host::open_read(user / "version.json"));
    fs::path elf = user / vjson.at("disc_id").get<std::string>();
    fs::path disc = disc_image(pos, user);

    fs::path program = build / "rt/dutyfree2000";
    fs::path table = build / "syscalls.tsv";
    for (const auto &p : {program, elf, table, disc}) {
        if (!df::host::is_file(p)) {
            usage_error("Missing " + p.string() + ". Check the version directory and disc image.");
        }
    }
    if (!df::host::change_dir(root / "run")) {
        usage_error("Cannot open run directory " + (root / "run").string());
    }

    std::string s_prog = program.string();
    std::string s_elf = elf.string();
    std::string s_table = table.string();
    std::string s_disc = disc.string();
    df::process::exec({s_prog, s_elf, s_table, s_disc});
    usage_error("Failed to launch " + s_prog);
}

} // namespace

int df::launcher::run(int argc, char **argv) {
    try {
        if (const char *override_bin = df::process::env("DUTYFREE2000_BIN");
            override_bin && *override_bin) {
            exec_system_binary(fs::path(override_bin), argc, argv);
        }
        const std::vector<std::string> args(argv + std::min(argc, 1), argv + argc);
        if (wants_system_binary(args)) {
            if (fs::path system_bin = resolve_system_binary(); !system_bin.empty()) {
                exec_system_binary(system_bin, argc, argv);
            }
        }
        if (wants_help(args)) {
            print_help();
            return 0;
        }
        launch_version(positionals(args));
    } catch (const Refusal &refusal) {
        return refused(refusal.message);
    } catch (const std::exception &e) {
        return refused(std::string(e.what()) + ". Check the output of df_tool build.");
    }
}
