// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_count.h"
#include "df_elf.h"
#include "df_recomp.h"
#include "df_release.h"
#include "df_ui_extract.h"
#include "df_versions.h"
#include "df_vu1.h"
#include "install.h"
#include "level/open_export.h"
#include "qcommon/com_pack.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int kExitFailure = 1;
constexpr int kExitUsage = 2;

constexpr const char *kVersionFlag = "--version";
constexpr const char *kDataDirFlag = "--data-dir";
constexpr const char *kDiscOutFlag = "--disc-out";
constexpr const char *kElfFlag = "--elf";
constexpr const char *kImageFlag = "--image";
constexpr const char *kUnitsFlag = "--units";
constexpr const char *kRootFlag = "--root";
constexpr const char *kUnitFlag = "--unit";
/** The folder of the repository that holds the data files. */
constexpr const char *kDataFolder = "data";

constexpr const char *kChangelogFileFlag = "--changelog-file";
constexpr const char *kRulesFlag = "--rules";
constexpr const char *kRepoFlag = "--repo";
constexpr const char *kAttestationIdFlag = "--attestation-id";
constexpr const char *kYaraxReceiptFlag = "--yarax-receipt";
constexpr const char *kAttestationReceiptFlag = "--attestation-receipt";
constexpr std::string_view kReleaseFlags[] = {kChangelogFileFlag, kRulesFlag,
                                              kRepoFlag,          kAttestationIdFlag,
                                              kYaraxReceiptFlag,  kAttestationReceiptFlag};

constexpr size_t kReleaseActionArg = 0;
constexpr size_t kReleaseTagArg = 1;
constexpr size_t kReleaseDirArg = 2;
constexpr size_t kReleaseHeadArgs = 3;

/** A command line split into the flags that take a value and the positional arguments. */
struct ParsedArgs {
    std::vector<std::pair<std::string, std::string>> flags;
    std::vector<std::string> pos;

    /** The value of the last occurrence of a flag, or nothing when the flag is absent. */
    std::optional<std::string> last(std::string_view name) const {
        std::optional<std::string> value;
        for (const auto &[flag, text] : flags) {
            if (flag == name) {
                value = text;
            }
        }
        return value;
    }

    /** Every value of a flag in command line order. */
    std::vector<std::string> all(std::string_view name) const {
        std::vector<std::string> values;
        for (const auto &[flag, text] : flags) {
            if (flag == name) {
                values.push_back(text);
            }
        }
        return values;
    }
};

/** Splits the arguments. A known flag with a value after it is a flag, anything else is positional.
 */
ParsedArgs parse_args(const std::vector<std::string> &args,
                      std::initializer_list<std::string_view> known) {
    ParsedArgs parsed;
    for (size_t i = 0; i < args.size(); ++i) {
        bool is_flag =
            i + 1 < args.size() && std::find(known.begin(), known.end(), args[i]) != known.end();
        if (is_flag) {
            parsed.flags.emplace_back(args[i], args[i + 1]);
            ++i;
        } else {
            parsed.pos.push_back(args[i]);
        }
    }
    return parsed;
}

/** The repository folder that the build recorded. */
fs::path default_repo_root() {
    return fs::path(DF_SOURCE_DIR);
}

/** The path that a flag names, or the fallback when the flag is absent. */
fs::path path_flag(const ParsedArgs &parsed, std::string_view name, const fs::path &fallback) {
    auto value = parsed.last(name);
    return value ? fs::path(*value) : fallback;
}

/** Runs the setup command: unpacks a disc or ELF into a folder. Returns the exit code. */
int cmd_setup(const std::vector<std::string> &args) {
    ParsedArgs parsed = parse_args(args, {kVersionFlag, kDiscOutFlag, kDataDirFlag});
    if (parsed.pos.size() != 2) {
        std::cerr << "usage: df_tool setup [--version V] [--disc-out P] <input> <out_dir>\n";
        return kExitUsage;
    }
    std::optional<fs::path> disc_out;
    if (auto value = parsed.last(kDiscOutFlag)) {
        disc_out = fs::path(*value);
    }
    fs::path data_dir = path_flag(parsed, kDataDirFlag, default_repo_root() / kDataFolder);
    df::run_setup(parsed.pos[0], parsed.pos[1], parsed.last(kVersionFlag), disc_out, data_dir);
    return 0;
}

/** Reads each image file into a VU1 program named after the file. */
std::vector<df::Vu1Program> read_image_programs(const std::vector<std::string> &images) {
    std::vector<df::Vu1Program> progs;
    for (const auto &name : images) {
        fs::path p(name);
        std::ifstream in(p, std::ios::binary);
        if (!in) {
            throw std::runtime_error("cannot open image " + p.string());
        }
        std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)),
                                 std::istreambuf_iterator<char>());
        progs.push_back(df::Vu1Program{p.stem().string(), 0, std::move(buf)});
    }
    return progs;
}

/** Runs the vu1-recomp command: writes the generated VU1 source. Returns the exit code. */
int cmd_vu1_recomp(const std::vector<std::string> &args) {
    ParsedArgs parsed = parse_args(args, {kElfFlag, kImageFlag, kUnitsFlag});
    std::optional<std::string> elf_path = parsed.last(kElfFlag);
    std::vector<std::string> images = parsed.all(kImageFlag);
    if (parsed.pos.size() != 1 || (elf_path.has_value() == !images.empty())) {
        std::cerr << "usage: df_tool vu1-recomp (--elf <elf> | --image <img>...) <output>\n";
        return kExitUsage;
    }
    std::vector<df::Vu1Program> progs;
    if (elf_path) {
        fs::path units_path = path_flag(parsed, kUnitsFlag, default_repo_root() / "data/units.tsv");
        progs = df::vu1_extract(df::Elf(df::read_bytes(*elf_path)), units_path);
    } else {
        progs = read_image_programs(images);
    }
    std::ofstream out(parsed.pos[0]);
    if (!out) {
        throw std::runtime_error("cannot write " + parsed.pos[0]);
    }
    out << df::vu1_generate(progs);
    return 0;
}

/** Runs the extract-ui command: writes the UI archive of a disc. Returns the exit code. */
int cmd_extract_ui(const std::vector<std::string> &args) {
    ParsedArgs parsed = parse_args(args, {kVersionFlag, kDataDirFlag});
    if (parsed.pos.size() != 2) {
        std::cerr << "usage: df_tool extract-ui [--version V] <disc> <archive.tsui>\n";
        return kExitUsage;
    }
    fs::path data_dir = path_flag(parsed, kDataDirFlag, default_repo_root() / kDataFolder);
    size_t count =
        df::write_ui_archive(parsed.pos[0], parsed.pos[1], parsed.last(kVersionFlag), data_dir);
    std::cout << "Extracted " << count << " UI archive records\n";
    return 0;
}

/** Runs the build command: builds the game from a disc or ELF. Returns the exit code. */
int cmd_build(const std::vector<std::string> &args) {
    ParsedArgs parsed = parse_args(args, {kVersionFlag, kRootFlag});
    if (parsed.pos.size() != 2) {
        std::cerr << "usage: df_tool build [--version V] <disc_or_elf> <work_dir>\n";
        return kExitUsage;
    }
    fs::path repo_root = path_flag(parsed, kRootFlag, default_repo_root());
    return df::run_full_build(repo_root, parsed.pos[0], parsed.pos[1], parsed.last(kVersionFlag));
}

/** Reads a whole file as text. Throws when it cannot be opened. */
std::string read_file(const fs::path &path) {
    std::string text;
    if (dfs::sys::read_file(path, text) != dfs::sys::Read::ok) {
        throw std::runtime_error("Cannot read " + path.string());
    }
    return text;
}

/** Runs the count-functions command: counts the functions of every game unit of the program, or
 *  lists those of one unit for the oracle. Returns the exit code. */
int cmd_count_functions(const std::vector<std::string> &args) {
    ParsedArgs parsed = parse_args(args, {kDataDirFlag, kUnitFlag});
    if (parsed.pos.size() != 1) {
        std::cerr << "usage: df_tool count-functions [--unit path] <us-2.0 elf>\n";
        return kExitUsage;
    }
    fs::path data_dir = path_flag(parsed, kDataDirFlag, default_repo_root() / kDataFolder);
    const auto functions =
        df::unit_functions(df::Elf(df::read_bytes(parsed.pos[0])).symbols(),
                           read_file(data_dir / "units.tsv"), read_file(data_dir / "promoted.tsv"));
    const auto unit = parsed.last(kUnitFlag);
    std::cout << (unit ? df::oracle_list(functions, *unit)
                       : df::count_report(df::count_units(functions)));
    return 0;
}

/** Reads the flags after the release action, tag and folder. Throws on an unknown or open flag. */
std::map<std::string, std::string> parse_release_options(const std::vector<std::string> &args) {
    std::map<std::string, std::string> options;
    for (size_t i = kReleaseHeadArgs; i < args.size(); i += 2) {
        bool known = std::find(std::begin(kReleaseFlags), std::end(kReleaseFlags), args[i]) !=
                     std::end(kReleaseFlags);
        if (!known || i + 1 >= args.size()) {
            throw std::runtime_error("Unknown or incomplete release option " + args[i]);
        }
        options[args[i]] = args[i + 1];
    }
    return options;
}

/** Prints each name after a title on a line of its own. */
void print_names(const char *title, const std::vector<std::string> &names) {
    for (const std::string &name : names) {
        std::cout << title << name << "\n";
    }
}

/** Extracts a disc into an empty folder, then converts each file of its packs to the open form and
 *  back, and holds the packs that the game builds from the open files to those of the disc, and the
 *  open music to its tracks. Prints what has no open form, was refused or came back different, and
 *  the region that the game reads from pack.json. Returns the exit code. */
int cmd_open_check(const std::vector<std::string> &args) {
    if (args.size() != 2) {
        std::cerr << "usage: df_tool open-check <disc> <empty_dir>\n";
        return kExitUsage;
    }
    const fs::path root = args[1];
    if (!fs::is_directory(root) || !fs::is_empty(root)) {
        throw std::runtime_error("The folder is missing or not empty");
    }
    std::cout << installer::extract(args[0], root, {}, {}).version << "\n";
    const auto manifest = dfs::read_pack_manifest(root);
    const std::string region(manifest ? dfs::pack_region(manifest->edition) : "");
    std::cout << "region " << (region.empty() ? "unknown" : region) << "\n";
    // An edition keeps no copy of the disc, so the image of the player gives the packs again.
    const fs::path disc = root / "disc_packs";
    fs::create_directory(disc);
    installer::extract_packs(args[0], disc);
    const df::level::OpenReport report =
        df::level::check_open_files(root, disc, installer::disc_music(args[0]));
    print_names("no open form: ", report.closed);
    print_names("refused: ", report.refused);
    print_names("different: ", report.differing);
    std::cout << "converted " << report.converted << "\n";
    std::cout << "music " << report.tracks << ", least match " << report.least_match << " dB\n";
    std::cout << "different " << report.differing.size() << "\n";
    std::cout << "refused " << report.refused.size() << "\n";
    std::cout << "no open form " << report.closed.size() << "\n";
    const bool same = report.differing.empty() && report.refused.empty();
    return same && !region.empty() ? 0 : kExitFailure;
}

/** The value of a release flag, or empty text when the flag is absent. */
std::string release_option(const std::map<std::string, std::string> &options, const char *flag) {
    auto it = options.find(flag);
    return it == options.end() ? std::string() : it->second;
}

/** Prints the release notes. Throws unless both receipt flags are present. */
void print_release_notes(const fs::path &dir, const std::string &tag,
                         const std::map<std::string, std::string> &options) {
    std::string yarax = release_option(options, kYaraxReceiptFlag);
    std::string attestation = release_option(options, kAttestationReceiptFlag);
    if (yarax.empty() || attestation.empty()) {
        throw std::runtime_error("release notes needs --yarax-receipt and --attestation-receipt");
    }
    std::string changelog;
    std::string changelog_path = release_option(options, kChangelogFileFlag);
    if (!changelog_path.empty()) {
        changelog = read_file(changelog_path);
    }
    std::cout << df::release_notes(dir, tag, read_file(yarax), read_file(attestation), changelog);
}

/** Runs the scan, attest or notes action of the release command. Returns the exit code. */
int run_release_action(const std::vector<std::string> &args) {
    const std::string &action = args[kReleaseActionArg];
    const std::string &tag = args[kReleaseTagArg];
    fs::path dir = args[kReleaseDirArg];
    auto options = parse_release_options(args);
    if (action == "scan") {
        std::string rules = release_option(options, kRulesFlag);
        if (rules.empty()) {
            throw std::runtime_error("release scan needs --rules");
        }
        std::cout << df::release_scan(dir, tag, rules);
        return 0;
    }
    if (action == "attest") {
        std::cout << df::release_attest(dir, tag, release_option(options, kRepoFlag),
                                        release_option(options, kAttestationIdFlag));
        return 0;
    }
    if (action == "notes") {
        print_release_notes(dir, tag, options);
        return 0;
    }
    std::cerr << "unknown release action: " << action << "\n";
    return kExitUsage;
}

/** Runs the release command: the changelog, scan, attest and notes actions. Returns the exit code.
 */
int cmd_release(const std::vector<std::string> &args) {
    if (!args.empty() && args[kReleaseActionArg] == "changelog") {
        // Reads commit subjects on stdin and writes bullet entries.
        std::ostringstream subjects;
        subjects << std::cin.rdbuf();
        std::cout << df::release_changelog(subjects.str());
        return 0;
    }
    if (args.size() < kReleaseHeadArgs) {
        std::cerr
            << "usage: df_tool release scan <tag> <dir> --rules F\n"
               "       df_tool release attest <tag> <dir> --repo OWNER/NAME --attestation-id ID\n"
               "       df_tool release notes <tag> <dir> --yarax-receipt F --attestation-receipt F"
               " [--changelog-file F]\n"
               "       df_tool release changelog < subjects\n";
        return kExitUsage;
    }
    return run_release_action(args);
}

} // namespace

/** Runs the df_tool command that the first argument names. Returns the exit code. */
int main(int argc, char **argv) {
    if (argc < 2) {
        std::cerr << "usage: df_tool "
                     "<setup|vu1-recomp|extract-ui|open-check|build|count-functions|release> ...\n";
        return kExitUsage;
    }
    std::string sub = argv[1];
    std::vector<std::string> args(argv + 2, argv + argc);
    try {
        if (sub == "setup") {
            return cmd_setup(args);
        }
        if (sub == "vu1-recomp") {
            return cmd_vu1_recomp(args);
        }
        if (sub == "extract-ui") {
            return cmd_extract_ui(args);
        }
        if (sub == "open-check") {
            return cmd_open_check(args);
        }
        if (sub == "build") {
            return cmd_build(args);
        }
        if (sub == "count-functions") {
            return cmd_count_functions(args);
        }
        if (sub == "release") {
            return cmd_release(args);
        }
        std::cerr << "unknown command: " << sub << "\n";
        return kExitUsage;
    } catch (const std::exception &e) {
        std::cerr << sub << ": " << e.what() << "\n";
        return kExitFailure;
    }
}
