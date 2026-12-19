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
#include <stdexcept>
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
        if (args[i] == "--version" && i + 1 < args.size())
            want_ver = args[++i];
        else if (args[i] == "--disc-out" && i + 1 < args.size())
            disc_out = args[++i];
        else if (args[i] == "--data-dir" && i + 1 < args.size())
            data_dir = args[++i];
        else
            pos.push_back(args[i]);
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
        if (args[i] == "--elf" && i + 1 < args.size())
            elf_path = args[++i];
        else if (args[i] == "--image" && i + 1 < args.size())
            images.emplace_back(args[++i]);
        else if (args[i] == "--units" && i + 1 < args.size())
            units_path = args[++i];
        else
            pos.push_back(args[i]);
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
            if (!in)
                throw std::runtime_error("cannot open image " + p.string());
            std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)),
                                     std::istreambuf_iterator<char>());
            progs.push_back(df::Vu1Program{p.stem().string(), 0, std::move(buf)});
        }
    }
    std::ofstream out(pos[0]);
    if (!out)
        throw std::runtime_error("cannot write " + pos[0]);
    out << df::vu1_generate(progs);
    return 0;
}

int cmd_extract_ui(const std::vector<std::string> &args) {
    std::optional<std::string> want_ver;
    fs::path data_dir = default_repo_root() / "data";
    std::vector<std::string> pos;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--version" && i + 1 < args.size())
            want_ver = args[++i];
        else if (args[i] == "--data-dir" && i + 1 < args.size())
            data_dir = args[++i];
        else
            pos.push_back(args[i]);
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
        if (args[i] == "--version" && i + 1 < args.size())
            want_ver = args[++i];
        else if (args[i] == "--root" && i + 1 < args.size())
            repo_root = args[++i];
        else
            pos.push_back(args[i]);
    }
    if (pos.size() != 2) {
        std::cerr << "usage: df_tool build [--version V] <disc_or_elf> <work_dir>\n";
        return 2;
    }
    return df::run_full_build(repo_root, pos[0], pos[1], want_ver);
}

std::string read_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

int cmd_release(const std::vector<std::string> &args) {
    if (!args.empty() && args[0] == "changelog") {
        // Reads commit subjects on stdin and writes bullet entries.
        std::string subjects((std::istreambuf_iterator<char>(std::cin)),
                             std::istreambuf_iterator<char>());
        std::cout << df::release_changelog(subjects);
        return 0;
    }
    if (args.size() < 3) {
        std::cerr
            << "usage: df_tool release scan <tag> <dir> --rules F\n"
               "       df_tool release attest <tag> <dir> --repo OWNER/NAME --attestation-id ID\n"
               "       df_tool release notes <tag> <dir> --yarax-receipt F --attestation-receipt F"
               " [--changelog-file F]\n"
               "       df_tool release changelog < subjects\n";
        return 2;
    }
    std::string action = args[0];
    std::string tag = args[1];
    fs::path dir = args[2];
    fs::path changelog_path, rules_path, yarax_path, attestation_path;
    std::string repo, attestation_id;
    for (size_t i = 3; i < args.size(); ++i) {
        bool more = i + 1 < args.size();
        if (args[i] == "--changelog-file" && more)
            changelog_path = args[++i];
        else if (args[i] == "--rules" && more)
            rules_path = args[++i];
        else if (args[i] == "--repo" && more)
            repo = args[++i];
        else if (args[i] == "--attestation-id" && more)
            attestation_id = args[++i];
        else if (args[i] == "--yarax-receipt" && more)
            yarax_path = args[++i];
        else if (args[i] == "--attestation-receipt" && more)
            attestation_path = args[++i];
        else
            throw std::runtime_error("Unknown or incomplete release option " + args[i]);
    }
    if (action == "scan") {
        if (rules_path.empty())
            throw std::runtime_error("release scan needs --rules");
        std::cout << df::release_scan(dir, tag, rules_path);
        return 0;
    }
    if (action == "attest") {
        std::cout << df::release_attest(dir, tag, repo, attestation_id);
        return 0;
    }
    if (action == "notes") {
        if (yarax_path.empty() || attestation_path.empty()) {
            throw std::runtime_error(
                "release notes needs --yarax-receipt and --attestation-receipt");
        }
        std::string changelog;
        if (!changelog_path.empty())
            changelog = read_file(changelog_path);
        std::cout << df::release_notes(dir, tag, read_file(yarax_path), read_file(attestation_path),
                                       changelog);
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
        if (sub == "setup")
            return cmd_setup(args);
        if (sub == "vu1-recomp")
            return cmd_vu1_recomp(args);
        if (sub == "extract-ui")
            return cmd_extract_ui(args);
        if (sub == "build")
            return cmd_build(args);
        if (sub == "release")
            return cmd_release(args);
        std::cerr << "unknown command: " << sub << "\n";
        return 2;
    } catch (const std::exception &e) {
        std::cerr << sub << ": " << e.what() << "\n";
        return 1;
    }
}
