// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

#ifndef DF_PACKAGE_SLUG
#define DF_PACKAGE_SLUG "dutyfree2000"
#endif

namespace {

fs::path expand_home(const std::string &raw) {
    if (!raw.empty() && raw[0] == '~' && (raw.size() == 1 || raw[1] == '/')) {
        const char *home = std::getenv("HOME");
        if (home && *home) {
            return fs::path(home) / raw.substr(raw.size() > 1 ? 2 : 1);
        }
    }
    return fs::path(raw);
}

void print_help() {
    std::cout
        << "usage: " << DF_PACKAGE_SLUG << " [--help] [directory] [disc]\n\n"
        << "Launch DutyFree2000 from an installed system package or a local build directory.\n\n"
        << "positional arguments:\n"
        << "  directory  version directory from df_tool build\n"
        << "  disc       disc image (defaults to user/disc.bin)\n";
}

[[noreturn]] void usage_error(const std::string &msg) {
    std::cerr << DF_PACKAGE_SLUG << ": error: " << msg << "\n";
    std::exit(2);
}

fs::path resolve_system_binary() {
    if (const char *override_bin = std::getenv("DUTYFREE2000_BIN"); override_bin && *override_bin) {
        return fs::path(override_bin);
    }
    std::error_code ec;
    fs::path self = fs::canonical("/proc/self/exe", ec);
    if (!ec) {
        fs::path sibling = self.parent_path() / DF_PACKAGE_SLUG;
        if (fs::is_regular_file(sibling, ec) && access(sibling.c_str(), X_OK) == 0) {
            return sibling;
        }
    }
    fs::path system_bin = fs::path("/usr/games") / DF_PACKAGE_SLUG;
    if (fs::exists(system_bin, ec) && access(system_bin.c_str(), X_OK) == 0) {
        return system_bin;
    }
    return {};
}

[[noreturn]] void exec_system_binary(const fs::path &binary, int argc, char **argv) {
    if (const char *home = std::getenv("HOME"); home && *home) {
        fs::path root(home);
        if (setenv("XDG_CONFIG_HOME", (root / ".config").c_str(), 1) != 0 ||
            setenv("XDG_DATA_HOME", (root / ".local/share").c_str(), 1) != 0) {
            usage_error("Cannot set the user directories");
        }
    }
    std::string target = binary.string();
    std::vector<char *> exec_argv;
    exec_argv.reserve(static_cast<size_t>(argc) + 1);
    exec_argv.push_back(target.data());
    for (int i = 1; i < argc; ++i) {
        exec_argv.push_back(argv[i]);
    }
    exec_argv.push_back(nullptr);
    execv(target.c_str(), exec_argv.data());
    usage_error("Failed to launch " + target);
}

/** True when the arguments are those of the installed game and not of a version directory. */
bool wants_system_binary(const std::vector<std::string> &args) {
    if (args.empty()) {
        return true;
    }
    const std::string_view first = args.front();
    return first == "--no-dialog" || first == "--disc" || first.starts_with("--disc=");
}

/** The positional arguments. Prints the help and exits when asked. */
std::vector<std::string> positionals(const std::vector<std::string> &args) {
    std::vector<std::string> pos;
    for (const std::string &a : args) {
        if (a == "-h" || a == "--help") {
            print_help();
            std::exit(0);
        }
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
    if (fs::is_regular_file(disc)) {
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

    std::ifstream vf(user / "version.json");
    if (!vf) {
        usage_error("Missing " + (user / "version.json").string() +
                    ". Check the version directory.");
    }
    nlohmann::json vjson = nlohmann::json::parse(vf);
    fs::path elf = user / vjson.at("disc_id").get<std::string>();
    fs::path disc = disc_image(pos, user);

    fs::path program = build / "rt/dutyfree2000";
    fs::path table = build / "syscalls.tsv";
    for (const auto &p : {program, elf, table, disc}) {
        if (!fs::is_regular_file(p)) {
            usage_error("Missing " + p.string() + ". Check the version directory and disc image.");
        }
    }
    if (chdir((root / "run").c_str()) != 0) {
        usage_error("Cannot open run directory " + (root / "run").string());
    }

    std::string s_prog = program.string();
    std::string s_elf = elf.string();
    std::string s_table = table.string();
    std::string s_disc = disc.string();
    char *exec_argv[] = {s_prog.data(), s_elf.data(), s_table.data(), s_disc.data(), nullptr};
    execv(s_prog.c_str(), exec_argv);
    usage_error("Failed to launch " + s_prog);
}

} // namespace

int main(int argc, char **argv) {
    try {
        if (const char *override_bin = std::getenv("DUTYFREE2000_BIN");
            override_bin && *override_bin) {
            exec_system_binary(fs::path(override_bin), argc, argv);
        }
        const std::vector<std::string> args(argv + std::min(argc, 1), argv + argc);
        if (wants_system_binary(args)) {
            if (fs::path system_bin = resolve_system_binary(); !system_bin.empty()) {
                exec_system_binary(system_bin, argc, argv);
            }
        }
        launch_version(positionals(args));
    } catch (const std::exception &e) {
        usage_error(std::string(e.what()) + ". Check the output of df_tool build.");
    }
}
