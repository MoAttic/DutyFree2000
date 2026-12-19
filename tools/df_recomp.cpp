// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include "chd.h"
#include "df_vu1.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>

#ifndef _WIN32
#include <cerrno>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace df {

namespace {

const std::vector<std::string> kSifOverrides = {
#define SIF(ns, name) #name,
#include "game/g_sif.inc"
#undef SIF
};

std::string toml_quote(const std::string &s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '\\' || c == '"')
            out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::optional<std::pair<uint32_t, uint32_t>> klib_range_from_units(const fs::path &units_path) {
    std::ifstream in(units_path);
    if (!in)
        return std::nullopt;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#' || line.rfind("order", 0) == 0)
            continue;
        std::vector<std::string> f;
        size_t pos = 0;
        while (true) {
            size_t t = line.find('\t', pos);
            if (t == std::string::npos) {
                f.push_back(line.substr(pos));
                break;
            }
            f.push_back(line.substr(pos, t - pos));
            pos = t + 1;
        }
        if (f.size() >= 5 && !f[2].empty() && f[1].size() >= 6 &&
            f[1].compare(f[1].size() - 6, 6, "klib.s") == 0) {
            return std::make_pair(static_cast<uint32_t>(std::stoul(f[2], nullptr, 16)),
                                  static_cast<uint32_t>(std::stoul(f[3], nullptr, 16)));
        }
    }
    return std::nullopt;
}

std::string default_git_runner(const fs::path &root, const std::vector<std::string> &args) {
    std::vector<std::string> cmd = {"git", "-C", root.string()};
    cmd.insert(cmd.end(), args.begin(), args.end());
    auto res = run_process(cmd);
    if (res.exit_code != 0) {
        throw std::runtime_error("git command failed: " + res.stderr_data);
    }
    return res.stdout_data;
}

std::string trim_newline(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
        s.pop_back();
    return s;
}

} // namespace

ProcessResult run_process(const std::vector<std::string> &args, const std::optional<fs::path> &cwd,
                          bool inherit_stdio) {
    if (args.empty())
        throw std::runtime_error("empty command");
#ifndef _WIN32
    int out_p[2] = {-1, -1};
    int err_p[2] = {-1, -1};
    if (!inherit_stdio) {
        if (pipe(out_p) != 0)
            throw std::runtime_error("pipe failed");
        if (pipe(err_p) != 0) {
            close(out_p[0]);
            close(out_p[1]);
            throw std::runtime_error("pipe failed");
        }
    }
    pid_t pid = fork();
    if (pid < 0) {
        if (!inherit_stdio) {
            close(out_p[0]);
            close(out_p[1]);
            close(err_p[0]);
            close(err_p[1]);
        }
        throw std::runtime_error("fork failed");
    }
    if (pid == 0) {
        if (cwd) {
            if (chdir(cwd->c_str()) != 0)
                _exit(126);
        }
        if (!inherit_stdio) {
            dup2(out_p[1], STDOUT_FILENO);
            dup2(err_p[1], STDERR_FILENO);
            close(out_p[0]);
            close(out_p[1]);
            close(err_p[0]);
            close(err_p[1]);
        }
        std::vector<char *> argv;
        argv.reserve(args.size() + 1);
        for (const auto &a : args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    ProcessResult result;
    if (!inherit_stdio) {
        close(out_p[1]);
        close(err_p[1]);
        struct Chan {
            int fd;
            std::string *dst;
        };
        Chan chans[2] = {{out_p[0], &result.stdout_data}, {err_p[0], &result.stderr_data}};
        int open_count = 2;
        while (open_count > 0) {
            struct pollfd pfds[2];
            int map[2];
            nfds_t n = 0;
            for (int i = 0; i < 2; ++i) {
                if (chans[i].fd < 0)
                    continue;
                pfds[n].fd = chans[i].fd;
                pfds[n].events = POLLIN;
                pfds[n].revents = 0;
                map[n] = i;
                ++n;
            }
            int pr = poll(pfds, n, -1);
            if (pr < 0) {
                if (errno == EINTR)
                    continue;
                for (int i = 0; i < 2; ++i) {
                    if (chans[i].fd >= 0) {
                        close(chans[i].fd);
                        chans[i].fd = -1;
                    }
                }
                break;
            }
            for (nfds_t k = 0; k < n; ++k) {
                Chan &c = chans[map[k]];
                short re = pfds[k].revents;
                if (re == 0)
                    continue;
                bool done = false;
                if (re & (POLLIN | POLLHUP)) {
                    char buf[4096];
                    ssize_t r = read(c.fd, buf, sizeof buf);
                    if (r > 0)
                        c.dst->append(buf, static_cast<size_t>(r));
                    else if (r == 0 || (errno != EINTR && errno != EAGAIN))
                        done = true;
                } else if (re & (POLLERR | POLLNVAL)) {
                    done = true;
                }
                if (done) {
                    if (!(re & POLLNVAL))
                        close(c.fd);
                    c.fd = -1;
                    --open_count;
                }
            }
        }
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status))
        result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        result.exit_code = 128 + WTERMSIG(status);
    else
        result.exit_code = 1;
    return result;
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
        if (s.type == 2 && !s.name.empty())
            names.insert(s.name);
    }
    std::vector<std::string> over;
    for (const auto &n : kSifOverrides) {
        if (names.count(n))
            over.push_back(n);
    }
    fs::create_directories(fs::absolute(toml_path).parent_path());
    std::ofstream out(toml_path);
    if (!out)
        throw std::runtime_error("cannot write " + toml_path.string());
    out << "[general]\n";
    out << "input = " << toml_quote(elf_path) << "\n";
    out << "output = " << toml_quote(outdir) << "\n";
    out << "single_file_output = false\nlow_memory_mode = true\n";
    out << "output_worker_threads = 2\npatch_syscalls = false\npatch_cop0 = false\npatch_cache = "
           "false\nskip = []\n";
    out << "stubs = [";
    for (size_t i = 0; i < over.size(); ++i) {
        if (i)
            out << ", ";
        out << "\"" << over[i] << "\"";
    }
    out << "]\n";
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
    auto rng = elf.mdebug_unit_range("klib.s");
    if (!rng && units_path && units_path->string() != "-") {
        rng = klib_range_from_units(*units_path);
    }
    if (!rng)
        throw std::runtime_error("cannot find klib.s range in " + elf_path.string());

    auto rows = elf.syscalls(*rng, elf.symbols());

    fs::create_directories(fs::absolute(out_path).parent_path());
    std::ofstream out(out_path);
    if (!out)
        throw std::runtime_error("cannot write " + out_path.string());
    out << "number\tname\taddress\n";
    for (const auto &r : rows) {
        if (r.has_num)
            out << r.num;
        else
            out << "None";
        out << "\t" << r.name << "\t0x" << std::hex << std::setfill('0') << std::setw(8) << r.addr
            << std::dec << "\n";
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
                                 ". Use a fresh work directory.");
    }
    std::string original = git(root, {"show", std::string("HEAD:") + kPs2RecompSource});
    const std::string fallback = "return ps2_runtime_calls::isStubName(function.name);";
    size_t pos = original.find(fallback);
    if (pos == std::string::npos ||
        original.find(fallback, pos + fallback.size()) != std::string::npos) {
        throw std::runtime_error("PS2Recomp stub selector changed. Review the pinned source.");
    }
    std::string patched = original;
    patched.replace(pos, fallback.size(), "return false;");

    fs::path path = root / kPs2RecompSource;
    std::ifstream in(path, std::ios::binary);
    std::string current((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (current == patched)
        return;
    if (current != original) {
        throw std::runtime_error("Unexpected edits in " + path.string() +
                                 ". Use a fresh work directory.");
    }
    std::ofstream out(path, std::ios::binary);
    if (!out)
        throw std::runtime_error("cannot write " + path.string());
    out.write(patched.data(), static_cast<std::streamsize>(patched.size()));
}

std::pair<std::string, nlohmann::ordered_json>
verify_and_write_program(const std::vector<uint8_t> &data, const fs::path &out_dir,
                         const std::optional<std::string> &want_version,
                         const std::vector<VersionInfo> &versions,
                         const std::optional<std::vector<IsoFile>> &disc_files) {
    std::string digest = sha256_hex(data.data(), data.size());
    const VersionInfo *info = detect_version_by_sha256(versions, digest);
    if (!info) {
        std::ostringstream os;
        os << "unknown program sha256 " << digest << " (supported: ";
        std::vector<std::string> ids;
        for (const auto &v : versions)
            ids.push_back(v.id);
        std::sort(ids.begin(), ids.end());
        for (size_t i = 0; i < ids.size(); ++i) {
            if (i)
                os << ", ";
            os << ids[i];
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
    fs::create_directories(out_dir);
    if (disc_files) {
        std::ofstream t(out_dir / "files.tsv");
        for (const auto &f : *disc_files) {
            t << f.path << "\t" << f.lba << "\t" << f.size << "\n";
        }
    }
    {
        std::ofstream ef(out_dir / info->disc_id, std::ios::binary);
        ef.write(reinterpret_cast<const char *>(data.data()),
                 static_cast<std::streamsize>(data.size()));
    }
    nlohmann::ordered_json meta = info->raw;
    meta["version"] = info->id;
    {
        std::ofstream mf(out_dir / "version.json");
        mf << meta.dump(2) << "\n";
    }
    size_t nfiles = disc_files ? disc_files->size() : 0;
    std::cout << "program ok [" << info->id << "] " << info->disc_id << " (" << data.size()
              << " bytes, " << nfiles << " disc files)\n";
    return {info->id, std::move(meta)};
}

void run_setup(const fs::path &input_path, const fs::path &out_dir,
               const std::optional<std::string> &want_version,
               const std::optional<fs::path> &disc_out, const fs::path &data_dir) {
    auto versions = load_versions(data_dir / "versions.json");
    if (!fs::is_regular_file(input_path)) {
        throw std::runtime_error("input file does not exist: " + input_path.string());
    }
    uint8_t head[4]{};
    {
        std::ifstream f(input_path, std::ios::binary);
        f.read(reinterpret_cast<char *>(head), 4);
    }
    auto compile_vu1 = [&](const fs::path &elf_path) {
        Elf elf = Elf::from_file(elf_path);
        std::string source = vu1_generate(vu1_extract(elf, data_dir / "units.tsv"));
        std::ofstream vf(out_dir / "vu1_generated.inc");
        vf << source;
    };

    if (head[0] == 0x7f && head[1] == 'E' && head[2] == 'L' && head[3] == 'F') {
        std::ifstream f(input_path, std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)),
                                  std::istreambuf_iterator<char>());
        auto [vid, meta] =
            verify_and_write_program(data, out_dir, want_version, versions, std::nullopt);
        (void)vid;
        compile_vu1(out_dir / meta.at("disc_id").get<std::string>());
        return;
    }

    std::unique_ptr<chd::Image> chd_img;
    std::unique_ptr<IsoReader> iso_ptr;
    fs::path disc_bin = input_path;
    std::string low_ext = to_lower_ascii(input_path.extension().string());
    if (low_ext == ".chd") {
        chd_img = std::make_unique<chd::Image>(input_path);
        if (disc_out) {
            disc_bin = fs::absolute(*disc_out);
            fs::create_directories(disc_bin.parent_path());
            if (!chd_img->expand(disc_bin)) {
                throw std::runtime_error("Invalid CHD image: " + input_path.string());
            }
            iso_ptr = std::make_unique<IsoReader>(disc_bin);
        } else {
            if (!chd_img->prepare()) {
                throw std::runtime_error("Invalid CHD image: " + input_path.string());
            }
            iso_ptr = std::make_unique<IsoReader>(*chd_img);
        }
    } else {
        if (low_ext == ".cue") {
            disc_bin = resolve_cue_bin(input_path);
        }
        iso_ptr = std::make_unique<IsoReader>(disc_bin);
    }

    IsoReader &iso = *iso_ptr;
    std::map<std::string, IsoFile> by_upper;
    for (const auto &f : iso.files())
        by_upper[to_upper_ascii(f.path)] = f;

    std::vector<std::string> boot_candidates;
    auto push_unique = [&](const std::string &id) {
        std::string up = to_upper_ascii(id);
        if (std::find(boot_candidates.begin(), boot_candidates.end(), up) ==
            boot_candidates.end()) {
            boot_candidates.push_back(up);
        }
    };
    if (auto it = by_upper.find("SYSTEM.CNF"); it != by_upper.end()) {
        auto cnf_bytes = iso.read_extent(it->second.lba, it->second.size);
        std::string cnf_text(reinterpret_cast<const char *>(cnf_bytes.data()), cnf_bytes.size());
        auto cnf = parse_system_cnf(cnf_text);
        if (auto bit = cnf.find("boot_file"); bit != cnf.end() && !bit->second.empty()) {
            push_unique(bit->second);
        }
    }
    if (want_version) {
        if (const auto *v = find_version_by_id(versions, *want_version)) {
            std::string up = to_upper_ascii(v->disc_id);
            if (std::find(boot_candidates.begin(), boot_candidates.end(), up) ==
                boot_candidates.end()) {
                boot_candidates.insert(boot_candidates.begin(), up);
            }
        }
    }
    for (const auto &did : candidate_disc_ids(versions))
        push_unique(did);

    std::optional<IsoFile> hit;
    for (const auto &cand : boot_candidates) {
        if (auto it = by_upper.find(cand); it != by_upper.end()) {
            hit = it->second;
            break;
        }
    }
    if (!hit)
        throw std::runtime_error("no known boot ELF found on disc " + disc_bin.string());

    auto elf_data = iso.read_extent(hit->lba, hit->size);
    auto [vid, meta] =
        verify_and_write_program(elf_data, out_dir, want_version, versions, iso.files());
    (void)vid;
    compile_vu1(out_dir / meta.at("disc_id").get<std::string>());
}

int run_full_build(const fs::path &repo_root, const fs::path &disc_or_elf, const fs::path &work_dir,
                   const std::optional<std::string> &want_version) {
    fs::path disc = fs::is_directory(disc_or_elf) ? (disc_or_elf / "disc.bin") : disc_or_elf;
    fs::path tmp_setup = work_dir / "tmp-setup";
    fs::create_directories(tmp_setup);
    fs::create_directories(work_dir / "third");
    fs::create_directories(work_dir / "build");

    const char *env_no_run = std::getenv("TS_NO_RUN");
    const char *env_keep = std::getenv("TS_KEEP_DISC");
    bool no_run = env_no_run && std::string_view(env_no_run) == "1";
    bool keep_disc = env_keep && std::string_view(env_keep) == "1";

    std::optional<fs::path> disc_out;
    if (to_lower_ascii(disc.extension().string()) == ".chd" && (!no_run || keep_disc)) {
        disc_out = tmp_setup / "disc.bin";
    }
    run_setup(disc, tmp_setup, want_version, disc_out, repo_root / "data");

    nlohmann::json vjson;
    {
        std::ifstream vf(tmp_setup / "version.json");
        vf >> vjson;
    }
    std::string ver = vjson.at("version").get<std::string>();
    std::string elf_name = vjson.at("disc_id").get<std::string>();

    fs::path vw = work_dir / ver;
    fs::create_directories(vw / "user");
    fs::create_directories(vw / "build/gen");
    fs::create_directories(vw / "build/inc");
    fs::create_directories(vw / "run");
    fs::rename(tmp_setup / "vu1_generated.inc", vw / "build/vu1_generated.inc");
    fs::rename(tmp_setup / elf_name, vw / "user" / elf_name);
    fs::rename(tmp_setup / "version.json", vw / "user/version.json");
    if (fs::exists(tmp_setup / "files.tsv"))
        fs::rename(tmp_setup / "files.tsv", vw / "user/files.tsv");
    fs::path run_disc = disc;
    if (fs::exists(tmp_setup / "disc.bin")) {
        fs::rename(tmp_setup / "disc.bin", vw / "user/disc.bin");
        run_disc = vw / "user/disc.bin";
    }
    {
        std::error_code ec;
        fs::remove_all(tmp_setup, ec);
    }

    auto require_ok = [](const ProcessResult &r, const char *what) {
        if (r.exit_code != 0)
            throw std::runtime_error(std::string(what) + " failed");
    };

    const char *env_recomp = std::getenv("PS2_RECOMP");
    const char *env_inc = std::getenv("TS_INC");
    const char *env_jobs = std::getenv("JOBS");
    std::string jobs = (env_jobs && *env_jobs) ? env_jobs : "4";
    fs::path recomp_bin;
    fs::path inc_src;
    if (env_recomp && *env_recomp) {
        recomp_bin = env_recomp;
        if (!env_inc || !*env_inc)
            throw std::runtime_error("Set TS_INC to the matching PS2Recomp runtime headers");
        inc_src = env_inc;
    } else {
        fs::path ps2recomp_src = work_dir / "third/PS2Recomp";
        const char *env_dir = std::getenv("PS2RECOMP_DIR");
        const char *env_repo = std::getenv("PS2RECOMP_REPO");
        std::string repo = (env_dir && *env_dir)     ? env_dir
                           : (env_repo && *env_repo) ? env_repo
                                                     : "https://github.com/ran-j/PS2Recomp.git";
        prepare_recomp(ps2recomp_src, repo);
        require_ok(run_process({"cmake", "-S", ps2recomp_src.string(), "-B",
                                (work_dir / "build/gen-tool").string(), "-G", "Ninja",
                                "-DCMAKE_BUILD_TYPE=Release", "-DPS2X_ENABLE_LTO=OFF",
                                "-DPS2X_BUILD_RUNTIME=OFF", "-DPS2X_BUILD_ANALYZER=OFF",
                                "-DPS2X_BUILD_TEST=OFF", "-DPS2X_BUILD_STUDIO=OFF"},
                               std::nullopt, true),
                   "cmake configure PS2Recomp");
        require_ok(run_process({"cmake", "--build", (work_dir / "build/gen-tool").string(),
                                "--target", "ps2_recomp", "--parallel", jobs},
                               std::nullopt, true),
                   "cmake build ps2_recomp");
        recomp_bin = work_dir / "build/gen-tool/ps2xRecomp/ps2_recomp";
        inc_src =
            (env_inc && *env_inc) ? fs::path(env_inc) : (ps2recomp_src / "ps2xRuntime/include");
    }

    generate_config(vw / "user" / elf_name, vw / "build/gen", vw / "build/gen.toml");
    require_ok(
        run_process({recomp_bin.string(), (vw / "build/gen.toml").string()}, std::nullopt, true),
        "ps2_recomp");
    fs::copy_file(inc_src / "ps2_runtime_macros.h", vw / "build/inc/ps2_runtime_macros.h",
                  fs::copy_options::overwrite_existing);
    extract_syscalls(vw / "user" / elf_name, vw / "build/syscalls.tsv",
                     repo_root / "data/units.tsv");

    std::string rt_jobs = (env_jobs && *env_jobs) ? env_jobs : "8";
    require_ok(run_process({"cmake", "-S", repo_root.string(), "-B", (vw / "build/rt").string(),
                            "-G", "Ninja", "-DBUILD_TESTING=OFF", "-DCMAKE_BUILD_TYPE=Release",
                            "-DTS_GEN=" + (vw / "build/gen").string(),
                            "-DTS_INC=" + (vw / "build/inc").string(), "-DTS_VERSION=" + ver,
                            "-DTS_VU1=" + (vw / "build/vu1_generated.inc").string()},
                           std::nullopt, true),
               "cmake configure runtime");
    require_ok(run_process({"cmake", "--build", (vw / "build/rt").string(), "--parallel", rt_jobs},
                           std::nullopt, true),
               "cmake build runtime");

    if (!no_run) {
        auto r =
            run_process({(vw / "build/rt/dutyfree2000").string(), (vw / "user" / elf_name).string(),
                         (vw / "build/syscalls.tsv").string(), run_disc.string()},
                        vw / "run", true);
        return r.exit_code;
    }
    return 0;
}

} // namespace df
