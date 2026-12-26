// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include "chd.h"
#include "df_vu1.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>

#ifndef _WIN32
#include <cerrno>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr auto kSifOverrides = std::to_array<std::string_view>({
#define SIF(ns, name) #name,
#include "game/g_sif.inc"
#undef SIF
});

constexpr int kHexBase = 16;
constexpr size_t kUnitFieldCount = 5;
constexpr size_t kUnitPathField = 1;
constexpr size_t kUnitStartField = 2;
constexpr size_t kUnitEndField = 3;
constexpr std::string_view kKlibSuffix = "klib.s";
constexpr int kAddressHexDigits = 8;
constexpr std::array<uint8_t, 4> kElfMagic = {0x7f, 'E', 'L', 'F'};

constexpr const char *kCannotWrite = "cannot write ";
constexpr const char *kFreshDirectoryHint = ". Use a fresh work directory.";
constexpr const char *kCmake = "cmake";
constexpr const char *kBuildDir = "build";
constexpr const char *kUserDir = "user";
constexpr const char *kVersionFile = "version.json";
constexpr const char *kDiscBinFile = "disc.bin";
constexpr const char *kFilesTsv = "files.tsv";
constexpr const char *kVu1Include = "vu1_generated.inc";
constexpr const char *kRecompTarget = "ps2_recomp";
constexpr const char *kReleaseFlag = "-DCMAKE_BUILD_TYPE=Release";
constexpr const char *kRuntimeMacros = "ps2_runtime_macros.h";
constexpr const char *kDefaultRecompRepo = "https://github.com/ran-j/PS2Recomp.git";
constexpr const char *kBootFileKey = "boot_file";
constexpr const char *kDiscIdKey = "disc_id";

#ifndef _WIN32
constexpr size_t kPipeEnds = 2;
constexpr size_t kChannelCount = 2;
constexpr int kExitCannotChdir = 126;
constexpr int kExitCannotExec = 127;
constexpr int kSignalExitBase = 128;
constexpr size_t kReadChunkBytes = 4096;
#endif

/** Quotes a text as a TOML basic string. */
std::string toml_quote(const std::string &s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

/** Reads the unit range of a units row that names klib.s, or returns none for other rows. */
std::optional<std::pair<uint32_t, uint32_t>> klib_range_of_row(const std::vector<std::string> &f) {
    if (f.size() < kUnitFieldCount || f[kUnitStartField].empty()) {
        return std::nullopt;
    }
    if (!std::string_view(f[kUnitPathField]).ends_with(kKlibSuffix)) {
        return std::nullopt;
    }
    return std::make_pair(static_cast<uint32_t>(std::stoul(f[kUnitStartField], nullptr, kHexBase)),
                          static_cast<uint32_t>(std::stoul(f[kUnitEndField], nullptr, kHexBase)));
}

/** True when a units line holds no row, because it is blank, a comment or the header. */
bool is_units_filler(const std::string &line) {
    return line.empty() || line[0] == '#' || line.rfind("order", 0) == 0;
}

/** Finds the address range of klib.s in the units file, or returns none when it has no row. */
std::optional<std::pair<uint32_t, uint32_t>> klib_range_from_units(const fs::path &units_path) {
    std::ifstream in(units_path);
    if (!in) {
        return std::nullopt;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (is_units_filler(line)) {
            continue;
        }
        if (auto range = klib_range_of_row(split_tab_fields(line))) {
            return range;
        }
    }
    return std::nullopt;
}

/** Runs git in a folder and returns what it prints. Throws when git fails. */
std::string default_git_runner(const fs::path &root, const std::vector<std::string> &args) {
    std::vector<std::string> cmd = {"git", "-C", root.string()};
    cmd.insert(cmd.end(), args.begin(), args.end());
    auto res = run_process(cmd);
    if (res.exit_code != 0) {
        throw std::runtime_error("git command failed: " + res.stderr_data);
    }
    return res.stdout_data;
}

/** Copies the text without its trailing line end characters. */
std::string trim_newline(std::string s) {
    const auto ends_line = [&] { return s.back() == '\n' || s.back() == '\r'; };
    while (!s.empty() && ends_line()) {
        s.pop_back();
    }
    return s;
}

#ifndef _WIN32

/** The read end and the write end of one pipe. */
using PipeEnds = std::array<int, kPipeEnds>;

/** The pipes that carry the output and the error text of a child back to its parent. */
struct ChildPipes {
    PipeEnds out{-1, -1};
    PipeEnds err{-1, -1};
};

/** One pipe read end that the parent drains into a string. */
struct Channel {
    int fd;
    std::string *dst;
};

/** The poll entries of the channels that are still open. */
struct PollSet {
    std::array<pollfd, kChannelCount> fds;
    std::array<size_t, kChannelCount> channel;
    nfds_t count;
};

/** Closes both ends of a pipe. */
void close_ends(const PipeEnds &ends) {
    close(ends[0]);
    close(ends[1]);
}

/** Opens the output pipe and the error pipe. Throws and closes what it opened on failure. */
void open_pipes(ChildPipes &pipes) {
    if (pipe(pipes.out.data()) != 0) {
        throw std::runtime_error("pipe failed");
    }
    if (pipe(pipes.err.data()) != 0) {
        close_ends(pipes.out);
        throw std::runtime_error("pipe failed");
    }
}

/** Runs in the forked child. Moves into the folder, wires the pipes and replaces the process. */
[[noreturn]] void run_child(const std::vector<std::string> &args,
                            const std::optional<fs::path> &cwd, const ChildPipes *pipes) {
    if (cwd && chdir(cwd->c_str()) != 0) {
        _exit(kExitCannotChdir);
    }
    if (pipes) {
        dup2(pipes->out[1], STDOUT_FILENO);
        dup2(pipes->err[1], STDERR_FILENO);
        close_ends(pipes->out);
        close_ends(pipes->err);
    }
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (const auto &a : args) {
        argv.push_back(const_cast<char *>(a.c_str()));
    }
    argv.push_back(nullptr);
    execvp(argv[0], argv.data());
    _exit(kExitCannotExec);
}

/** Lists the poll entries of the channels that are still open. */
PollSet open_channels(const std::array<Channel, kChannelCount> &chans) {
    PollSet set{};
    for (size_t i = 0; i < chans.size(); ++i) {
        if (chans[i].fd < 0) {
            continue;
        }
        set.fds[set.count] = pollfd{chans[i].fd, POLLIN, 0};
        set.channel[set.count] = i;
        ++set.count;
    }
    return set;
}

/** Reads what a channel offers and returns true when the channel is finished. */
bool pump_channel(Channel &c, short revents) {
    if (revents & (POLLIN | POLLHUP)) {
        char buf[kReadChunkBytes];
        ssize_t r = read(c.fd, buf, sizeof buf);
        if (r > 0) {
            c.dst->append(buf, static_cast<size_t>(r));
            return false;
        }
        const bool broken = errno != EINTR && errno != EAGAIN;
        return r == 0 || broken;
    }
    return (revents & (POLLERR | POLLNVAL)) != 0;
}

/** Closes the channels that are still open. */
void close_channels(std::array<Channel, kChannelCount> &chans) {
    for (Channel &c : chans) {
        if (c.fd >= 0) {
            close(c.fd);
            c.fd = -1;
        }
    }
}

/** Serves the channels that polled ready and returns how many of them finished. */
int serve_ready(std::array<Channel, kChannelCount> &chans, const PollSet &set) {
    int finished = 0;
    for (nfds_t k = 0; k < set.count; ++k) {
        Channel &c = chans[set.channel[k]];
        short revents = set.fds[k].revents;
        if (revents == 0 || !pump_channel(c, revents)) {
            continue;
        }
        if (!(revents & POLLNVAL)) {
            close(c.fd);
        }
        c.fd = -1;
        ++finished;
    }
    return finished;
}

/** Reads both channels until each one ends. */
void drain_channels(std::array<Channel, kChannelCount> &chans) {
    int open_count = static_cast<int>(kChannelCount);
    while (open_count > 0) {
        PollSet set = open_channels(chans);
        if (poll(set.fds.data(), set.count, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            close_channels(chans);
            return;
        }
        open_count -= serve_ready(chans, set);
    }
}

/** The exit code that a wait status stands for, counting a signal as 128 plus its number. */
int exit_code_of(int status) {
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return kSignalExitBase + WTERMSIG(status);
    }
    return 1;
}

/** Forks the child, collects its output when asked and waits for it. */
ProcessResult run_posix(const std::vector<std::string> &args, const std::optional<fs::path> &cwd,
                        bool inherit_stdio) {
    ChildPipes pipes;
    if (!inherit_stdio) {
        open_pipes(pipes);
    }
    pid_t pid = fork();
    if (pid < 0) {
        if (!inherit_stdio) {
            close_ends(pipes.out);
            close_ends(pipes.err);
        }
        throw std::runtime_error("fork failed");
    }
    if (pid == 0) {
        run_child(args, cwd, inherit_stdio ? nullptr : &pipes);
    }
    ProcessResult result;
    if (!inherit_stdio) {
        close(pipes.out[1]);
        close(pipes.err[1]);
        std::array<Channel, kChannelCount> chans = {
            {{pipes.out[0], &result.stdout_data}, {pipes.err[0], &result.stderr_data}}};
        drain_channels(chans);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    result.exit_code = exit_code_of(status);
    return result;
}

#endif

/** Runs a child on the console and throws when it does not exit with zero. */
void run_checked(const std::vector<std::string> &args, const char *what) {
    if (run_process(args, std::nullopt, true).exit_code != 0) {
        throw std::runtime_error(std::string(what) + " failed");
    }
}

/** Applies the edits of one patch to the pinned text. Each old text must occur exactly once. */
std::string apply_edits(std::string text, const RecompPatch &patch) {
    for (const RecompEdit &edit : patch.edits) {
        const size_t pos = text.find(edit.from);
        if (pos == std::string::npos ||
            text.find(edit.from, pos + edit.from.size()) != std::string::npos) {
            throw std::runtime_error(std::string("PS2Recomp patched text changed in ") +
                                     patch.source + ". Review the pinned source.");
        }
        text.replace(pos, edit.from.size(), edit.to);
    }
    return text;
}

/** Returns the text to write for one patch, or none when the file already holds it. Throws when the
 * file holds anything but the pinned or the patched text. */
std::optional<std::string> patched_source(const fs::path &root, const RecompPatch &patch,
                                          const GitRunner &git) {
    const std::string original = git(root, {"show", std::string("HEAD:") + patch.source});
    std::string patched = apply_edits(original, patch);
    const fs::path path = root / patch.source;
    std::string current;
    if (dfs::sys::read_file(path, current) != dfs::sys::Read::ok) {
        throw std::runtime_error("Cannot read " + path.string() + kFreshDirectoryHint);
    }
    if (current == patched) {
        return std::nullopt;
    }
    if (current != original) {
        throw std::runtime_error("Unexpected edits in " + path.string() + kFreshDirectoryHint);
    }
    return patched;
}

/** Replaces one source file with the text. */
void write_source(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        throw std::runtime_error(kCannotWrite + path.string());
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/** Lists the symbol names that the PS2Recomp config stubs out, in override order. */
std::vector<std::string> stub_names(const std::set<std::string> &names) {
    std::vector<std::string> over;
    for (const std::string_view n : kSifOverrides) {
        const std::string name(n);
        if (names.count(name)) {
            over.push_back(name);
        }
    }
    return over;
}

/** Writes the PS2Recomp config text. */
void write_config(std::ostream &out, const std::string &elf_path, const std::string &outdir,
                  const std::vector<std::string> &stubs) {
    out << "[general]\n";
    out << "input = " << toml_quote(elf_path) << "\n";
    out << "output = " << toml_quote(outdir) << "\n";
    out << "single_file_output = false\nlow_memory_mode = true\n";
    out << "output_worker_threads = 2\npatch_syscalls = false\npatch_cop0 = false\npatch_cache = "
           "false\nskip = []\n";
    out << "stubs = [";
    for (size_t i = 0; i < stubs.size(); ++i) {
        if (i) {
            out << ", ";
        }
        out << "\"" << stubs[i] << "\"";
    }
    out << "]\n";
}

/** Writes one syscall row as the number or None, the name and the hex address. */
void write_syscall_row(std::ostream &out, const Syscall &r) {
    if (r.has_num) {
        out << r.num;
    } else {
        out << "None";
    }
    out << "\t" << r.name << "\t0x" << std::hex << std::setfill('0') << std::setw(kAddressHexDigits)
        << r.addr << std::dec << "\n";
}

/** The upper case boot file ids that a disc may carry, with the likeliest first. */
using BootCandidates = std::vector<std::string>;

/** Adds the upper case form of an id unless the list already has it. */
void push_unique(BootCandidates &candidates, const std::string &id) {
    std::string up = to_upper_ascii(id);
    if (std::find(candidates.begin(), candidates.end(), up) == candidates.end()) {
        candidates.push_back(up);
    }
}

/** Reads the boot file that SYSTEM.CNF names, or returns none when the disc has no such file. */
std::optional<std::string> system_cnf_boot_file(IsoReader &iso,
                                                const std::map<std::string, IsoFile> &by_upper) {
    auto it = by_upper.find("SYSTEM.CNF");
    if (it == by_upper.end()) {
        return std::nullopt;
    }
    auto bytes = iso.read_extent(it->second.lba, it->second.size);
    auto cnf =
        parse_system_cnf(std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
    auto boot = cnf.find(kBootFileKey);
    if (boot == cnf.end() || boot->second.empty()) {
        return std::nullopt;
    }
    return boot->second;
}

/** Lists the boot ids to try: the SYSTEM.CNF file, the wanted version, then every known id. */
BootCandidates boot_candidates(IsoReader &iso, const std::map<std::string, IsoFile> &by_upper,
                               const std::vector<VersionInfo> &versions,
                               const std::optional<std::string> &want_version) {
    BootCandidates candidates;
    if (auto boot = system_cnf_boot_file(iso, by_upper)) {
        push_unique(candidates, *boot);
    }
    const VersionInfo *wanted =
        want_version ? find_version_by_id(versions, *want_version) : nullptr;
    if (wanted) {
        std::string up = to_upper_ascii(wanted->disc_id);
        if (std::find(candidates.begin(), candidates.end(), up) == candidates.end()) {
            candidates.insert(candidates.begin(), up);
        }
    }
    for (const auto &did : candidate_disc_ids(versions)) {
        push_unique(candidates, did);
    }
    return candidates;
}

/** A disc image opened for reading, with the CHD image that backs the reader when there is one. */
struct OpenDisc {
    std::unique_ptr<chd::Image> chd;
    std::unique_ptr<IsoReader> iso;
    fs::path bin;
};

/** Opens a CHD image, expanding it to the output file when one is given. */
OpenDisc open_chd(const fs::path &input_path, const std::optional<fs::path> &disc_out) {
    OpenDisc disc;
    disc.bin = input_path;
    disc.chd = std::make_unique<chd::Image>(input_path);
    if (disc_out) {
        disc.bin = fs::absolute(*disc_out);
        fs::create_directories(disc.bin.parent_path());
        if (!disc.chd->expand(disc.bin)) {
            throw std::runtime_error("Invalid CHD image: " + input_path.string());
        }
        disc.iso = std::make_unique<IsoReader>(disc.bin);
        return disc;
    }
    if (!disc.chd->prepare()) {
        throw std::runtime_error("Invalid CHD image: " + input_path.string());
    }
    disc.iso = std::make_unique<IsoReader>(*disc.chd);
    return disc;
}

/** Opens a CHD, cue or raw disc image. */
OpenDisc open_disc(const fs::path &input_path, const std::optional<fs::path> &disc_out) {
    std::string ext = to_lower_ascii(input_path.extension().string());
    if (ext == ".chd") {
        return open_chd(input_path, disc_out);
    }
    OpenDisc disc;
    disc.bin = (ext == ".cue") ? resolve_cue_bin(input_path) : input_path;
    disc.iso = std::make_unique<IsoReader>(disc.bin);
    return disc;
}

/** Reads a whole file into memory. */
std::vector<uint8_t> read_file_bytes(const fs::path &path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                std::istreambuf_iterator<char>());
}

/** True when the file starts with the ELF magic. */
bool starts_with_elf_magic(const fs::path &path) {
    std::array<uint8_t, kElfMagic.size()> head{};
    std::ifstream f(path, std::ios::binary);
    f.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
    return head == kElfMagic;
}

/** Generates the VU1 source include from the program ELF and writes it to the output folder. */
void compile_vu1(const fs::path &elf_path, const fs::path &out_dir, const fs::path &data_dir) {
    Elf elf = Elf::from_file(elf_path);
    std::string source = vu1_generate(vu1_extract(elf, data_dir / "units.tsv"));
    std::ofstream vf(out_dir / kVu1Include);
    vf << source;
}

/** Finds the disc file of the first boot id that the disc holds. Throws when none is present. */
IsoFile find_boot_file(const std::map<std::string, IsoFile> &by_upper,
                       const BootCandidates &candidates, const fs::path &disc_bin) {
    for (const auto &cand : candidates) {
        if (auto it = by_upper.find(cand); it != by_upper.end()) {
            return it->second;
        }
    }
    throw std::runtime_error("no known boot ELF found on disc " + disc_bin.string());
}

/** The environment overrides that steer the full build. */
struct BuildEnv {
    bool no_run = false;
    bool keep_disc = false;
    std::string recomp_bin;
    std::string runtime_inc;
    std::string jobs;
    std::string recomp_dir;
    std::string recomp_repo;
};

/** Copies a C string from the environment, or an empty text when it is unset. */
std::string env_text(const char *value) {
    return value ? value : "";
}

/** Reads the build overrides from the process environment. */
BuildEnv read_build_env() {
    const char *env_no_run = dfs::sys::host_env("TS_NO_RUN");
    const char *env_keep = dfs::sys::host_env("TS_KEEP_DISC");
    const char *env_recomp = dfs::sys::host_env("PS2_RECOMP");
    const char *env_inc = dfs::sys::host_env("TS_INC");
    const char *env_jobs = dfs::sys::host_env("JOBS");
    const char *env_dir = dfs::sys::host_env("PS2RECOMP_DIR");
    const char *env_repo = dfs::sys::host_env("PS2RECOMP_REPO");
    BuildEnv env;
    env.no_run = env_no_run && std::string_view(env_no_run) == "1";
    env.keep_disc = env_keep && std::string_view(env_keep) == "1";
    env.recomp_bin = env_text(env_recomp);
    env.runtime_inc = env_text(env_inc);
    env.jobs = env_text(env_jobs);
    env.recomp_dir = env_text(env_dir);
    env.recomp_repo = env_text(env_repo);
    return env;
}

/** The folders and files of one version under the work folder. */
struct Layout {
    fs::path user;
    fs::path build;
    fs::path gen;
    fs::path inc;
    fs::path rt;
    fs::path run;
    fs::path gen_toml;
    fs::path syscalls;
    fs::path vu1_inc;
};

/** Builds the layout of the version folder. */
Layout make_layout(const fs::path &vw) {
    Layout lay;
    lay.user = vw / kUserDir;
    lay.build = vw / kBuildDir;
    lay.gen = lay.build / "gen";
    lay.inc = lay.build / "inc";
    lay.rt = lay.build / "rt";
    lay.run = vw / "run";
    lay.gen_toml = lay.build / "gen.toml";
    lay.syscalls = lay.build / "syscalls.tsv";
    lay.vu1_inc = lay.build / kVu1Include;
    return lay;
}

/** The setup files moved into their version folder. */
struct Staged {
    Layout layout;
    std::string version;
    std::string elf_name;
    fs::path run_disc;
};

/** Moves the setup files out of the temporary folder into the folder of their version. */
Staged stage_setup_files(const fs::path &tmp_setup, const fs::path &work_dir,
                         const fs::path &disc) {
    nlohmann::json vjson;
    {
        std::ifstream vf(tmp_setup / kVersionFile);
        vf >> vjson;
    }
    Staged staged;
    staged.version = vjson.at("version").get<std::string>();
    staged.elf_name = vjson.at(kDiscIdKey).get<std::string>();
    staged.layout = make_layout(work_dir / staged.version);
    const Layout &lay = staged.layout;
    fs::create_directories(lay.user);
    fs::create_directories(lay.gen);
    fs::create_directories(lay.inc);
    fs::create_directories(lay.run);
    fs::rename(tmp_setup / kVu1Include, lay.vu1_inc);
    fs::rename(tmp_setup / staged.elf_name, lay.user / staged.elf_name);
    fs::rename(tmp_setup / kVersionFile, lay.user / kVersionFile);
    if (fs::exists(tmp_setup / kFilesTsv)) {
        fs::rename(tmp_setup / kFilesTsv, lay.user / kFilesTsv);
    }
    staged.run_disc = disc;
    if (fs::exists(tmp_setup / kDiscBinFile)) {
        fs::rename(tmp_setup / kDiscBinFile, lay.user / kDiscBinFile);
        staged.run_disc = lay.user / kDiscBinFile;
    }
    std::error_code ec;
    fs::remove_all(tmp_setup, ec);
    return staged;
}

/** The PS2Recomp program and the runtime headers that match it. */
struct RecompTools {
    fs::path binary;
    fs::path runtime_headers;
};

/** The job count of the build, from the environment or the fallback text. */
std::string jobs_or(const BuildEnv &env, const char *fallback) {
    return env.jobs.empty() ? fallback : env.jobs;
}

/** Takes the PS2Recomp program and headers that the environment names. */
RecompTools recomp_tools_from_env(const BuildEnv &env) {
    if (env.runtime_inc.empty()) {
        throw std::runtime_error("Set TS_INC to the matching PS2Recomp runtime headers");
    }
    return RecompTools{env.recomp_bin, env.runtime_inc};
}

/** The git source of PS2Recomp: the directory override, the repo override or the upstream. */
std::string recomp_source_repo(const BuildEnv &env) {
    if (!env.recomp_dir.empty()) {
        return env.recomp_dir;
    }
    if (!env.recomp_repo.empty()) {
        return env.recomp_repo;
    }
    return kDefaultRecompRepo;
}

/** Fetches, patches and builds PS2Recomp in the work folder. */
RecompTools build_recomp_tools(const fs::path &work_dir, const BuildEnv &env) {
    fs::path src = work_dir / "third/PS2Recomp";
    fs::path gen_tool = work_dir / kBuildDir / "gen-tool";
    prepare_recomp(src, recomp_source_repo(env));
    run_checked({kCmake, "-S", src.string(), "-B", gen_tool.string(), "-G", "Ninja", kReleaseFlag,
                 "-DPS2X_ENABLE_LTO=OFF", "-DPS2X_BUILD_RUNTIME=OFF", "-DPS2X_BUILD_ANALYZER=OFF",
                 "-DPS2X_BUILD_TEST=OFF", "-DPS2X_BUILD_STUDIO=OFF"},
                "cmake configure PS2Recomp");
    run_checked({kCmake, "--build", gen_tool.string(), "--target", kRecompTarget, "--parallel",
                 jobs_or(env, "4")},
                "cmake build ps2_recomp");
    fs::path headers =
        env.runtime_inc.empty() ? fs::path(src / "ps2xRuntime/include") : fs::path(env.runtime_inc);
    return RecompTools{gen_tool / "ps2xRecomp" / kRecompTarget, headers};
}

/** Runs PS2Recomp on the program and writes the config, the headers and the syscall table. */
void generate_sources(const Staged &staged, const RecompTools &tools, const fs::path &units) {
    const Layout &lay = staged.layout;
    fs::path elf = lay.user / staged.elf_name;
    generate_config(elf, lay.gen, lay.gen_toml);
    run_checked({tools.binary.string(), lay.gen_toml.string()}, kRecompTarget);
    fs::copy_file(tools.runtime_headers / kRuntimeMacros, lay.inc / kRuntimeMacros,
                  fs::copy_options::overwrite_existing);
    extract_syscalls(elf, lay.syscalls, units);
}

/** Configures and builds the runtime for the generated sources. */
void build_runtime(const fs::path &repo_root, const Staged &staged, const BuildEnv &env) {
    const Layout &lay = staged.layout;
    run_checked({kCmake, "-S", repo_root.string(), "-B", lay.rt.string(), "-G", "Ninja",
                 "-DBUILD_TESTING=OFF", kReleaseFlag, "-DTS_GEN=" + lay.gen.string(),
                 "-DTS_INC=" + lay.inc.string(), "-DTS_VERSION=" + staged.version,
                 "-DTS_VU1=" + lay.vu1_inc.string()},
                "cmake configure runtime");
    run_checked({kCmake, "--build", lay.rt.string(), "--parallel", jobs_or(env, "8")},
                "cmake build runtime");
}

/** Throws unless the digest names a supported program and, when asked, the wanted version. */
const VersionInfo &detect_program(const std::vector<VersionInfo> &versions,
                                  const std::string &digest,
                                  const std::optional<std::string> &want_version) {
    const VersionInfo *info = detect_version_by_sha256(versions, digest);
    if (!info) {
        std::vector<std::string> ids;
        for (const auto &v : versions) {
            ids.push_back(v.id);
        }
        std::sort(ids.begin(), ids.end());
        std::ostringstream os;
        os << "unknown program sha256 " << digest << " (supported: ";
        for (size_t i = 0; i < ids.size(); ++i) {
            os << (i ? ", " : "") << ids[i];
        }
        os << ")";
        throw std::runtime_error(os.str());
    }
    if (want_version && *want_version != info->id) {
        const VersionInfo *want = find_version_by_id(versions, *want_version);
        std::string want_sha = want ? want->sha256 : "";
        throw std::runtime_error("program is " + info->id + " (" + info->disc_id + ", sha256 " +
                                 digest + "), expected " + *want_version + " (" + want_sha + ")");
    }
    return *info;
}

/** Writes the disc file list, the program file and its metadata. Returns the metadata. */
nlohmann::ordered_json write_program_files(const std::vector<uint8_t> &data,
                                           const fs::path &out_dir, const VersionInfo &info,
                                           const std::optional<std::vector<IsoFile>> &disc_files) {
    fs::create_directories(out_dir);
    if (disc_files) {
        std::ofstream t(out_dir / kFilesTsv);
        for (const auto &f : *disc_files) {
            t << f.path << "\t" << f.lba << "\t" << f.size << "\n";
        }
    }
    std::ofstream ef(out_dir / info.disc_id, std::ios::binary);
    ef.write(reinterpret_cast<const char *>(data.data()),
             static_cast<std::streamsize>(data.size()));
    nlohmann::ordered_json meta = info.raw;
    meta["version"] = info.id;
    std::ofstream mf(out_dir / kVersionFile);
    mf << meta.dump(2) << "\n";
    return meta;
}

} // namespace

std::vector<std::string> split_tab_fields(const std::string &line) {
    std::vector<std::string> fields;
    size_t pos = 0;
    while (true) {
        size_t tab = line.find('\t', pos);
        if (tab == std::string::npos) {
            fields.push_back(line.substr(pos));
            return fields;
        }
        fields.push_back(line.substr(pos, tab - pos));
        pos = tab + 1;
    }
}

ProcessResult run_process(const std::vector<std::string> &args, const std::optional<fs::path> &cwd,
                          bool inherit_stdio) {
    if (args.empty()) {
        throw std::runtime_error("empty command");
    }
#ifndef _WIN32
    return run_posix(args, cwd, inherit_stdio);
#else
    (void)cwd;
    (void)inherit_stdio;
    throw std::runtime_error("run_process is supported on POSIX hosts");
#endif
}

std::tuple<size_t, size_t, size_t>
generate_config_from_symbols(const std::vector<ElfSymbol> &symbols, const std::string &elf_path,
                             const std::string &outdir, const fs::path &toml_path) {
    std::set<std::string> names;
    for (const auto &s : symbols) {
        if (s.type == 2 && !s.name.empty()) {
            names.insert(s.name);
        }
    }
    std::vector<std::string> over = stub_names(names);
    fs::create_directories(fs::absolute(toml_path).parent_path());
    std::ofstream out(toml_path);
    if (!out) {
        throw std::runtime_error(kCannotWrite + toml_path.string());
    }
    write_config(out, elf_path, outdir, over);
    return {names.size(), over.size(), names.size() - over.size()};
}

std::tuple<size_t, size_t, size_t> generate_config(const fs::path &elf_path, const fs::path &outdir,
                                                   const fs::path &toml_path) {
    Elf elf = Elf::from_file(elf_path);
    return generate_config_from_symbols(elf.symbols(), elf_path.string(), outdir.string(),
                                        toml_path);
}

size_t extract_syscalls(const fs::path &elf_path, const fs::path &out_path,
                        const std::optional<fs::path> &units_path) {
    Elf elf = Elf::from_file(elf_path);
    auto rng = elf.mdebug_unit_range(kKlibSuffix);
    if (!rng && units_path && units_path->string() != "-") {
        rng = klib_range_from_units(*units_path);
    }
    if (!rng) {
        throw std::runtime_error("cannot find klib.s range in " + elf_path.string());
    }

    auto rows = elf.syscalls(*rng, elf.symbols());

    fs::create_directories(fs::absolute(out_path).parent_path());
    std::ofstream out(out_path);
    if (!out) {
        throw std::runtime_error(kCannotWrite + out_path.string());
    }
    out << "number\tname\taddress\n";
    for (const auto &r : rows) {
        write_syscall_row(out, r);
    }
    return rows.size();
}

void prepare_recomp(const fs::path &root, const std::string &repo, const GitRunner &git_runner) {
    GitRunner git = git_runner ? git_runner : default_git_runner;
    if (!fs::exists(root)) {
        fs::create_directories(root);
        git(root, {"init", "-q"});
        git(root, {"fetch", "--depth=1", repo, kPs2RecompRef});
        git(root, {"checkout", "-q", "--detach", kPs2RecompRef});
    }
    std::string head = trim_newline(git(root, {"rev-parse", "HEAD"}));
    if (head != kPs2RecompRef) {
        throw std::runtime_error("Wrong PS2Recomp revision in " + root.string() +
                                 kFreshDirectoryHint);
    }
    std::vector<std::pair<fs::path, std::string>> pending;
    for (const RecompPatch &patch : kPs2RecompPatches) {
        if (auto patched = patched_source(root, patch, git)) {
            pending.emplace_back(root / patch.source, std::move(*patched));
        }
    }
    for (const auto &[path, text] : pending) {
        write_source(path, text);
    }
}

std::pair<std::string, nlohmann::ordered_json>
verify_and_write_program(const std::vector<uint8_t> &data, const fs::path &out_dir,
                         const std::optional<std::string> &want_version,
                         const std::vector<VersionInfo> &versions,
                         const std::optional<std::vector<IsoFile>> &disc_files) {
    std::string digest = sha256_hex(data.data(), data.size());
    const VersionInfo &info = detect_program(versions, digest, want_version);
    nlohmann::ordered_json meta = write_program_files(data, out_dir, info, disc_files);
    size_t nfiles = disc_files ? disc_files->size() : 0;
    std::cout << "program ok [" << info.id << "] " << info.disc_id << " (" << data.size()
              << " bytes, " << nfiles << " disc files)\n";
    return {info.id, std::move(meta)};
}

void run_setup(const fs::path &input_path, const fs::path &out_dir,
               const std::optional<std::string> &want_version,
               const std::optional<fs::path> &disc_out, const fs::path &data_dir) {
    auto versions = load_versions(data_dir / "versions.json");
    if (!fs::is_regular_file(input_path)) {
        throw std::runtime_error("input file does not exist: " + input_path.string());
    }
    if (starts_with_elf_magic(input_path)) {
        auto data = read_file_bytes(input_path);
        auto [vid, meta] =
            verify_and_write_program(data, out_dir, want_version, versions, std::nullopt);
        compile_vu1(out_dir / meta.at(kDiscIdKey).get<std::string>(), out_dir, data_dir);
        return;
    }

    OpenDisc disc = open_disc(input_path, disc_out);
    IsoReader &iso = *disc.iso;
    std::map<std::string, IsoFile> by_upper;
    for (const auto &f : iso.files()) {
        by_upper[to_upper_ascii(f.path)] = f;
    }

    IsoFile hit =
        find_boot_file(by_upper, boot_candidates(iso, by_upper, versions, want_version), disc.bin);
    auto elf_data = iso.read_extent(hit.lba, hit.size);
    auto [vid, meta] =
        verify_and_write_program(elf_data, out_dir, want_version, versions, iso.files());
    compile_vu1(out_dir / meta.at(kDiscIdKey).get<std::string>(), out_dir, data_dir);
}

int run_full_build(const fs::path &repo_root, const fs::path &disc_or_elf, const fs::path &work_dir,
                   const std::optional<std::string> &want_version) {
    fs::path disc = fs::is_directory(disc_or_elf) ? (disc_or_elf / kDiscBinFile) : disc_or_elf;
    fs::path tmp_setup = work_dir / "tmp-setup";
    fs::create_directories(tmp_setup);
    fs::create_directories(work_dir / "third");
    fs::create_directories(work_dir / kBuildDir);

    const BuildEnv env = read_build_env();
    std::optional<fs::path> disc_out;
    const bool keeps_disc = !env.no_run || env.keep_disc;
    if (to_lower_ascii(disc.extension().string()) == ".chd" && keeps_disc) {
        disc_out = tmp_setup / kDiscBinFile;
    }
    run_setup(disc, tmp_setup, want_version, disc_out, repo_root / "data");

    const Staged staged = stage_setup_files(tmp_setup, work_dir, disc);
    const RecompTools tools =
        env.recomp_bin.empty() ? build_recomp_tools(work_dir, env) : recomp_tools_from_env(env);
    generate_sources(staged, tools, repo_root / "data/units.tsv");
    build_runtime(repo_root, staged, env);

    if (env.no_run) {
        return 0;
    }
    const Layout &lay = staged.layout;
    return run_process({(lay.rt / "dutyfree2000").string(), (lay.user / staged.elf_name).string(),
                        lay.syscalls.string(), staged.run_disc.string()},
                       lay.run, true)
        .exit_code;
}

} // namespace df
