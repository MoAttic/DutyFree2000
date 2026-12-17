// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_elf.h"
#include "df_recomp.h"
#include "df_release.h"
#include "df_ui_extract.h"
#include "df_versions.h"
#include "df_vu1.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path default_repo_root() {
    return fs::path(DF_SOURCE_DIR);
}

int cmd_setup(const std::vector<std::string> &args) {
    std::optional<std::string> want_ver;
    std::optional<fs::path> disc_out;
    fs::path data_dir = default_repo_root() / "data";
    std::vector<std::string> pos;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--version" && i + 1 < args.size()) want_ver = args[++i];
        else if (args[i] == "--disc-out" && i + 1 < args.size()) disc_out = args[++i];
        else if (args[i] == "--data-dir" && i + 1 < args.size()) data_dir = args[++i];
        else pos.push_back(args[i]);
    }
    if (pos.size() != 2) {
        std::cerr << "usage: df_tool setup [--version V] [--disc-out P] <input> <out_dir>\n";
        return 2;
    }
    df::run_setup(pos[0], pos[1], want_ver, disc_out, data_dir);
    return 0;
}

int cmd_vu1_recomp(const std::vector<std::string> &args) {
    std::optional<fs::path> elf_path;
    std::vector<fs::path> images;
    fs::path units_path = default_repo_root() / "data/units.tsv";
    std::vector<std::string> pos;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--elf" && i + 1 < args.size()) elf_path = args[++i];
        else if (args[i] == "--image" && i + 1 < args.size()) images.emplace_back(args[++i]);
        else if (args[i] == "--units" && i + 1 < args.size()) units_path = args[++i];
        else pos.push_back(args[i]);
    }
    if (pos.size() != 1 || (elf_path.has_value() == !images.empty())) {
        std::cerr << "usage: df_tool vu1-recomp (--elf <elf> | --image <img>...) <output>\n";
        return 2;
    }
    std::vector<df::Vu1Program> progs;
    if (elf_path) {
        progs = df::vu1_extract(df::Elf::from_file(*elf_path), units_path);
    } else {
        for (const auto &p : images) {
            std::ifstream in(p, std::ios::binary);
            if (!in) throw std::runtime_error("cannot open image " + p.string());
            std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            progs.push_back(df::Vu1Program{p.stem().string(), 0, std::move(buf)});
        }
    }
    std::ofstream out(pos[0]);
    if (!out) throw std::runtime_error("cannot write " + pos[0]);
    out << df::vu1_generate(progs);
    return 0;
}

int cmd_extract_ui(const std::vector<std::string> &args) {
    std::optional<std::string> want_ver;
    fs::path data_dir = default_repo_root() / "data";
    std::vector<std::string> pos;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--version" && i + 1 < args.size()) want_ver = args[++i];
        else if (args[i] == "--data-dir" && i + 1 < args.size()) data_dir = args[++i];
        else pos.push_back(args[i]);
    }
    if (pos.size() != 2) {
        std::cerr << "usage: df_tool extract-ui [--version V] <disc> <archive.tsui>\n";
        return 2;
    }
    size_t count = df::write_ui_archive(pos[0], pos[1], want_ver, data_dir);
    std::cout << "Extracted " << count << " UI archive records\n";
    return 0;
}

int cmd_build(const std::vector<std::string> &args) {
    std::optional<std::string> want_ver;
    fs::path repo_root = default_repo_root();
    std::vector<std::string> pos;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--version" && i + 1 < args.size()) want_ver = args[++i];
        else if (args[i] == "--root" && i + 1 < args.size()) repo_root = args[++i];
        else pos.push_back(args[i]);
    }
    if (pos.size() != 2) {
        std::cerr << "usage: df_tool build [--version V] <disc_or_elf> <work_dir>\n";
        return 2;
    }
    return df::run_full_build(repo_root, pos[0], pos[1], want_ver);
}

int cmd_release(const std::vector<std::string> &args) {
    if (!args.empty() && args[0] == "changelog") {
        // Reads commit subjects on stdin and writes bullet entries.
        std::string subjects((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        std::cout << df::release_changelog(subjects);
        return 0;
    }
    if (args.size() < 3) {
        std::cerr << "usage: df_tool release (scan|notes) <tag> <dir> [--repo-url U] [--run-url U]\n"
                     "       df_tool release changelog < subjects\n";
        return 2;
    }
    std::string action = args[0];
    std::string tag = args[1];
    fs::path dir = args[2];
    std::string repo_url;
    std::string run_url;
    fs::path changelog_path;
    for (size_t i = 3; i < args.size(); ++i) {
        if (args[i] == "--repo-url" && i + 1 < args.size()) repo_url = args[++i];
        else if (args[i] == "--run-url" && i + 1 < args.size()) run_url = args[++i];
        else if (args[i] == "--changelog-file" && i + 1 < args.size()) changelog_path = args[++i];
        else throw std::runtime_error("Unknown or incomplete release option " + args[i]);
    }
    if (action == "scan") {
        std::cout << df::release_scan(dir, tag);
        return 0;
    }
    if (action == "notes") {
        if (repo_url.empty() || run_url.empty()) {
            std::cerr << "supply --repo-url and --run-url\n";
            return 2;
        }
        std::string changelog;
        if (!changelog_path.empty()) {
            std::ifstream cf(changelog_path, std::ios::binary);
            changelog.assign((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
        }
        std::string receipt((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
        std::cout << df::release_notes(dir, tag, receipt, repo_url, run_url, changelog);
        return 0;
    }
    std::cerr << "unknown release action: " << action << "\n";
    return 2;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "usage: df_tool <setup|vu1-recomp|extract-ui|build|release> ...\n";
        return 2;
    }
    std::string sub = argv[1];
    std::vector<std::string> args(argv + 2, argv + argc);
    try {
        if (sub == "setup") return cmd_setup(args);
        if (sub == "vu1-recomp") return cmd_vu1_recomp(args);
        if (sub == "extract-ui") return cmd_extract_ui(args);
        if (sub == "build") return cmd_build(args);
        if (sub == "release") return cmd_release(args);
        std::cerr << "unknown command: " << sub << "\n";
        return 2;
    } catch (const std::exception &e) {
        std::cerr << sub << ": " << e.what() << "\n";
        return 1;
    }
}
