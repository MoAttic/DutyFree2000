// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path expand_home(const std::string &raw) {
    if (!raw.empty() && raw[0] == '~' && (raw.size() == 1 || raw[1] == '/')) {
        const char *home = std::getenv("HOME");
        if (home && *home) return fs::path(home) / raw.substr(raw.size() > 1 ? 2 : 1);
    }
    return fs::path(raw);
}

void print_help() {
    std::cout << "usage: dutyfree2000 [--help] [directory] [disc]\n\n"
              << "Launch a local DutyFree2000 build.\n\n"
              << "positional arguments:\n"
              << "  directory  version directory under the work directory\n"
              << "  disc       disc image (defaults to user/disc.bin)\n";
}

[[noreturn]] void usage_error(const std::string &msg) {
    std::cerr << "dutyfree2000: error: " << msg << "\n";
    std::exit(2);
}

} // namespace

int main(int argc, char **argv) {
    std::vector<std::string> pos;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            print_help();
            return 0;
        }
        if (!a.empty() && a[0] == '-') usage_error("unrecognized option " + a);
        pos.push_back(a);
    }
    if (pos.size() > 2) usage_error("too many arguments");

    try {
        std::string dir_arg;
        if (!pos.empty()) {
            dir_arg = pos[0];
        } else {
            std::cout << "Version directory from df_tool build: " << std::flush;
            if (!std::getline(std::cin, dir_arg) || dir_arg.empty()) {
                usage_error("Missing version directory.");
            }
        }
        fs::path root = fs::weakly_canonical(fs::absolute(expand_home(dir_arg)));
        fs::path user = root / "user";
        fs::path build = root / "build";

        std::ifstream vf(user / "version.json");
        if (!vf) usage_error("Missing " + (user / "version.json").string() + ". Check the version directory.");
        nlohmann::json vjson = nlohmann::json::parse(vf);
        std::string disc_id = vjson.at("disc_id").get<std::string>();
        fs::path elf = user / disc_id;
        fs::path disc = user / "disc.bin";
        if (pos.size() >= 2) {
            disc = fs::weakly_canonical(fs::absolute(expand_home(pos[1])));
        } else if (!fs::is_regular_file(disc)) {
            std::cout << "Disc image: " << std::flush;
            std::string disc_arg;
            if (!std::getline(std::cin, disc_arg) || disc_arg.empty()) {
                usage_error("Missing disc image.");
            }
            disc = fs::weakly_canonical(fs::absolute(expand_home(disc_arg)));
        }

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
        setenv("TS_WINDOW", "1", 1);
        setenv("TS_REALTIME", "1", 1);

        std::string s_prog = program.string();
        std::string s_elf = elf.string();
        std::string s_table = table.string();
        std::string s_disc = disc.string();
        char *exec_argv[] = {s_prog.data(), s_elf.data(), s_table.data(), s_disc.data(), nullptr};
        execv(s_prog.c_str(), exec_argv);
        usage_error("Failed to launch " + s_prog);
    } catch (const std::exception &e) {
        usage_error(std::string(e.what()) + ". Check the output of df_tool build.");
    }
}
