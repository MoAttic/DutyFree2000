// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include <shimmy/crash.h>
#include <shimmy/desktop.h>
#include <shimmy/paths.h>
#include <shimmy/uninstall.h>
#include <shimmy/wizard.h>
#include <map>
#include <algorithm>
#include <cassert>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

static std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void test_wizard(const fs::path &folder) {
    ShimmyGameDescriptor game{};
    game.id = "dutyfree2000";
    game.version = "1.1.0";
    ShimmyWizardState state{};
    shimmy_wizard_init(&state, &game);
    assert(!shimmy_wizard_go_next(&state));
    assert(!shimmy_wizard_go_back(&state));
    assert(shimmy_wizard_set_media(&state, "disc.iso"));
    assert(shimmy_wizard_go_next(&state) && state.step == SHIMMY_STEP_DESTINATION);
    shimmy_wizard_set_destination(&state, "");
    assert(!shimmy_wizard_go_next(&state));
    shimmy_wizard_set_destination(&state, folder.c_str());
    assert(shimmy_wizard_go_next(&state) && state.step == SHIMMY_STEP_READY);
    assert(shimmy_wizard_go_back(&state) && state.step == SHIMMY_STEP_DESTINATION);
    assert(shimmy_compare_versions("1.0.0", game.version).tone == SHIMMY_TONE_POSITIVE);
    assert(shimmy_compare_versions("1.1.0", game.version).tone == SHIMMY_TONE_NEUTRAL);
    assert(shimmy_compare_versions("2.0.0", game.version).tone == SHIMMY_TONE_WARNING);
    auto target = folder / "shimmy-version";
    fs::create_directories(target);
    std::ofstream(target / "version.txt") << "1.1.0-beta.2";
    game.version = "1.1.0-beta.10";
    shimmy_wizard_set_destination(&state, target.c_str());
    assert(state.version_summary.relation == SHIMMY_VER_UPGRADE);
    fs::remove(target / "version.txt");
    fs::remove(target);
    shimmy_wizard_destroy(&state);
    char formatted[256]{}, err[128]{};
    assert(shimmy_desktop_format_exec("/opt/My Games/dutyfree2000", formatted, sizeof formatted, err, sizeof err));
    assert(shimmy_desktop_validate_clean_exec(formatted, err, sizeof err));
    assert(!shimmy_desktop_validate_clean_exec("/opt/dutyfree2000 --flag", err, sizeof err));
}

int main(int argc, char **argv) {
    assert(argc >= 3);
    fs::path root = fs::canonical(argv[1]);
    fs::path build = fs::canonical(argv[2]);

    test_wizard(build);
    const auto readme = read_str(root / "README.md");
    assert(readme.find("<img src=\"assets/dutyfree2000-title.png\"") != std::string::npos);
    assert(readme.find("<sup>Free font by <a href=\"https://chequered.ink/\">Chequered Ink</a></sup>") !=
           std::string::npos);
    assert(readme.find("restored from the [*TimeSplitters* decompilation effort](https://github.com/MoAttic/TimeSplittersDecomp)") !=
           std::string::npos);
    assert(readme.find("> [!TIP]") == std::string::npos);
    assert(readme.find("Install portable mode") == std::string::npos);
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        if (it->path() == root / ".git" || it->path() == root / ".scratch") {
            it.disable_recursion_pending();
            continue;
        }
        auto ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        assert(ext != ".otf" && ext != ".ttf");
    }

    auto activitySource = read_str(root / "packaging/android/activity.cpp");
    assert(activitySource.find("AINPUT_SOURCE_CLASS_JOYSTICK") != std::string::npos);
    assert(activitySource.find("AMotionEvent_getX(") == std::string::npos);
    assert(activitySource.find("AMotionEvent_getY(") == std::string::npos);
    assert(activitySource.find("AMOTION_EVENT_ACTION_UP") == std::string::npos);
    auto create = activitySource.find("void ANativeActivity_onCreate(");
    assert(create != std::string::npos);
    auto registration = activitySource.substr(create, activitySource.find("\n}", create) - create);
    for (auto binding : {"onPause = on_suspend;", "onStop = on_suspend;",
                         "onResume = on_resume;", "onDestroy = on_destroy;"})
        assert(registration.find(std::string("activity->callbacks->") + binding) != std::string::npos);
    for (auto handler : {"on_suspend", "on_resume", "on_destroy"}) {
        auto start = activitySource.find(std::string("void ") + handler + "(ANativeActivity");
        assert(start < create);
        auto body = activitySource.substr(start, activitySource.find("\n}", start) - start);
        auto call = std::string(handler) == "on_resume" ? "audio_resume();" : "audio_suspend();";
        assert(body.find(std::string("dfs::sys::") + call) != std::string::npos);
    }
    auto setup = read_str(root / "packaging/native/setup.h");
    assert(setup.find("shimmy_installer_main(") != std::string::npos);
    auto targets = read_str(root / "cmake/installer.cmake");
    assert(targets.find("shimmy_add_win32_manifest_and_icon(") != std::string::npos);
    assert(targets.find("shimmy_add_run_bundle(") != std::string::npos);
    for (const auto &file : fs::directory_iterator(root / "packaging/windows")) {
        assert(file.path().extension() != ".rc");
        assert(file.path().extension() != ".manifest");
    }

    nlohmann::json port = nlohmann::json::parse(read_str(root / "port.json"));
    std::string name = port.at("install").at("package").get<std::string>();

    fs::path stage = build / "df-packaging-stage-test";
    fs::remove_all(stage);
    fs::create_directories(stage);

    assert(df::run_process({"cmake", "--install", build.string(), "--component", "deb",
                            "--prefix", stage.string()}).exit_code == 0);

    fs::path prog_dir = stage / "lib/games" / name;
    fs::path launcher = prog_dir / "launch";
    fs::path desktop = stage / "share/applications" / (name + ".desktop");
    fs::path icon_hicolor = stage / "share/icons/hicolor/1024x1024/apps" / (name + ".png");
    fs::path icon_pixmap = stage / "share/pixmaps" / (name + ".png");
    fs::path docs = stage / "share/doc" / name;

    std::set<fs::path> expected = {
        launcher, prog_dir / "VERSION", prog_dir / "LICENSE", prog_dir / "README.md",
        desktop, icon_hicolor, icon_pixmap,
        docs / "copyright", docs / "README.md", docs / "LICENSE",
    };
#ifdef DF_HAS_STANDALONE_DEB
    fs::path game_bin = prog_dir / name;
    fs::path games_link = stage / "games" / name;
    expected.insert(game_bin);
    expected.insert(games_link);
#endif
    std::set<fs::path> actual;
    for (const auto &ent : fs::recursive_directory_iterator(stage)) {
        if (!ent.is_directory() || ent.is_symlink()) actual.insert(ent.path());
    }
    assert(actual == expected);

#ifdef DF_HAS_STANDALONE_DEB
    assert(access(game_bin.c_str(), X_OK) == 0);
    assert(fs::is_symlink(games_link));
    assert(fs::read_symlink(games_link) == fs::path("../lib/games") / name / name);
#endif

    assert(read_str(desktop) == read_str(root / "packaging/linux" / (name + ".desktop")));
    assert(read_str(docs / "copyright") == read_str(root / "packaging/linux/copyright"));
    assert(read_str(icon_hicolor) == read_str(root / "assets" / (name + "-game-icon.png")));
    assert(read_str(icon_pixmap) == read_str(root / "assets" / (name + "-game-icon.png")));
    for (const char *f : {"LICENSE", "README.md"}) {
        assert(read_str(docs / f) == read_str(root / f));
        assert(read_str(prog_dir / f) == read_str(root / f));
    }
    assert(!read_str(prog_dir / "VERSION").empty());

    std::string copyright_txt = read_str(docs / "copyright");
    assert(copyright_txt.find("Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/") != std::string::npos);
    assert(copyright_txt.find("License: GPL-3.0-or-later") != std::string::npos);

    std::string lic = read_str(docs / "LICENSE");
    assert(lic.find("Version 3, 29 June 2007") != std::string::npos &&
           lic.find("END OF TERMS AND CONDITIONS") != std::string::npos);

    std::string desk = read_str(desktop);
    assert(desk.find("Type=Application") != std::string::npos);
    assert(desk.find("Name=" + port.at("install").at("product").get<std::string>()) != std::string::npos);
    assert(desk.find("GenericName=Game") != std::string::npos);
    assert(desk.find("Exec=/usr/lib/games/" + name + "/launch") != std::string::npos);
    assert(desk.find("Icon=" + name) != std::string::npos);
    assert(desk.find("Terminal=false") != std::string::npos);

    assert(access(launcher.c_str(), X_OK) == 0);
    assert(df::run_process({launcher.string(), "--help"}).exit_code == 0);
    assert(df::run_process({launcher.string(), stage.string()}).exit_code == 2);

    // Exercise actual launcher execv using tiny compiled helpers (zero shell!).
    for (const char *d : {"build/rt", "user", "run"}) fs::create_directories(stage / d);
    fs::path stub_src = stage / "echo_args.cpp";
    fs::path program = stage / "build/rt/dutyfree2000";
    std::ofstream(stub_src)
        << "#include <cstdio>\n#include <cstdlib>\n#include <unistd.h>\n"
        << "int main(int argc, char **argv) {\n"
        << "  char cwd[4096]; if (!getcwd(cwd, sizeof cwd)) return 1;\n"
        << "  std::printf(\"%s\\n%s\\n\", cwd, std::getenv(\"TS_WINDOW\") ? std::getenv(\"TS_WINDOW\") : \"\");\n"
        << "  for (int i = 1; i < argc; ++i) std::printf(\"%s\\n\", argv[i]);\n"
        << "  return 0;\n}\n";
    assert(df::run_process({"g++", "-std=c++20", stub_src.string(), "-o", program.string()}).exit_code == 0);
    std::ofstream(stage / "user/version.json") << "{\"disc_id\":\"test.elf\"}";
    fs::path f_elf = stage / "user/test.elf";
    fs::path f_tab = stage / "build/syscalls.tsv";
    fs::path f_disc = stage / "user/disc.bin";
    for (const auto &p : {f_elf, f_tab, f_disc}) std::ofstream(p) << "x";

    auto res = df::run_process({launcher.string(), stage.string()});
    assert(res.exit_code == 0);
    std::string expected_out = (stage / "run").string() + "\n1\n" +
                               f_elf.string() + "\n" + f_tab.string() + "\n" + f_disc.string() + "\n";
    assert(res.stdout_data == expected_out);

    // Exercise installed desktop launcher mode: normalizes XDG dirs to $HOME and forwards args to DUTYFREE2000_BIN.
    {
        fs::path xdg_src = stage / "echo_xdg.cpp";
        fs::path xdg_bin = stage / "echo_xdg";
        fs::path fake_home = stage / "xdg-home";
        fs::create_directories(fake_home);
        std::ofstream(xdg_src)
            << "#include <cstdio>\n#include <cstdlib>\n"
            << "int main(int argc, char **argv) {\n"
            << "  std::printf(\"%s\\n%s\\n\", std::getenv(\"XDG_CONFIG_HOME\") ? std::getenv(\"XDG_CONFIG_HOME\") : \"\","
            << "              std::getenv(\"XDG_DATA_HOME\") ? std::getenv(\"XDG_DATA_HOME\") : \"\");\n"
            << "  for (int i = 1; i < argc; ++i) std::printf(\"%s\\n\", argv[i]);\n"
            << "  return 0;\n}\n";
        assert(df::run_process({"g++", "-std=c++20", xdg_src.string(), "-o", xdg_bin.string()}).exit_code == 0);
        const std::string saved_home = std::getenv("HOME") ? std::getenv("HOME") : "";
        const std::string saved_cfg = std::getenv("XDG_CONFIG_HOME") ? std::getenv("XDG_CONFIG_HOME") : "";
        const std::string saved_data = std::getenv("XDG_DATA_HOME") ? std::getenv("XDG_DATA_HOME") : "";
        assert(setenv("HOME", fake_home.c_str(), 1) == 0);
        assert(setenv("XDG_CONFIG_HOME", (stage / "isolated-cfg").c_str(), 1) == 0);
        assert(setenv("XDG_DATA_HOME", (stage / "isolated-data").c_str(), 1) == 0);
        assert(setenv("DUTYFREE2000_BIN", xdg_bin.c_str(), 1) == 0);
        auto xdg_res = df::run_process({launcher.string(), "--probe-arg"});
        unsetenv("DUTYFREE2000_BIN");
        if (!saved_home.empty()) setenv("HOME", saved_home.c_str(), 1);
        if (!saved_cfg.empty()) setenv("XDG_CONFIG_HOME", saved_cfg.c_str(), 1); else unsetenv("XDG_CONFIG_HOME");
        if (!saved_data.empty()) setenv("XDG_DATA_HOME", saved_data.c_str(), 1); else unsetenv("XDG_DATA_HOME");
        assert(xdg_res.exit_code == 0);
        assert(xdg_res.stdout_data ==
               (fake_home / ".config").string() + "\n" + (fake_home / ".local/share").string() + "\n--probe-arg\n");
    }

    // Verify monotonic Debian version ordering in cmake/package_version.cmake.
    {
        fs::path vrepo = stage / "ver-repo";
        fs::create_directories(vrepo);
        assert(df::run_process({"git", "init", "-q", "-b", "main", vrepo.string()}).exit_code == 0);
        auto git_commit = [&](const std::string &content) {
            std::ofstream(vrepo / "file.txt", std::ios::app) << content << "\n";
            assert(df::run_process({"git", "-C", vrepo.string(), "add", "file.txt"}).exit_code == 0);
            assert(df::run_process({"git", "-C", vrepo.string(),
                                    "-c", "user.name=test", "-c", "user.email=test@example.invalid",
                                    "commit", "-qm", "change"}).exit_code == 0);
        };
        auto eval_ver = [&](const fs::path &repo, const std::string &base, const std::string &override_ver,
                            bool require_git = false) {
            fs::path out = stage / "ver.out";
            fs::remove(out);
            std::vector<std::string> cmd = {
                "cmake",
                "-DSOURCE=" + repo.string(),
                "-DVERSION=" + base,
                "-DOVERRIDE=" + override_ver,
                "-DOUT=" + out.string(),
            };
            if (require_git) cmd.push_back("-DDF_REQUIRE_GIT_VERSION=ON");
            cmd.push_back("-P");
            cmd.push_back((root / "cmake/package_version.cmake").string());
            auto r = df::run_process(cmd);
            return std::pair<int, std::string>{r.exit_code, r.exit_code == 0 ? read_str(out) : r.stderr_data};
        };
        auto field = [](const std::string &text, const std::string &key) {
            std::string prefix = key + "=";
            auto pos = text.find(prefix);
            assert(pos != std::string::npos);
            auto end = text.find('\n', pos);
            return text.substr(pos + prefix.size(), end == std::string::npos ? std::string::npos : end - pos - prefix.size());
        };

        git_commit("one");
        auto [rc1, out1] = eval_ver(vrepo, "0.1.0-unstable", "");
        assert(rc1 == 0);
        std::string deb1 = field(out1, "deb");
        assert(deb1.rfind("0.1.0~unstable+1.g", 0) == 0);

        git_commit("two");
        auto [rc2, out2] = eval_ver(vrepo, "0.1.0-unstable", "");
        assert(rc2 == 0);
        std::string deb2 = field(out2, "deb");
        assert(deb2.rfind("0.1.0~unstable+2.g", 0) == 0);

        auto [rc_ov, out_ov] = eval_ver(vrepo, "0.1.0-unstable", "1.0.0-rc.1");
        assert(rc_ov == 0 && field(out_ov, "version") == "1.0.0-rc.1" && field(out_ov, "deb") == "1.0.0~rc.1");

        assert(df::run_process({"git", "-C", vrepo.string(), "tag", "v0.1.0"}).exit_code == 0);
        auto [rc_tag, out_tag] = eval_ver(vrepo, "0.1.0-unstable", "");
        assert(rc_tag == 0 && field(out_tag, "version") == "0.1.0" && field(out_tag, "deb") == "0.1.0");

        fs::path shallow = stage / "ver-shallow";
        assert(df::run_process({"git", "clone", "-q", "--depth", "1", "file://" + vrepo.string(), shallow.string()}).exit_code == 0);
        auto [rc_sh_strict, err_sh] = eval_ver(shallow, "0.1.0-unstable", "", true);
        assert(rc_sh_strict != 0 && err_sh.find("shallow clone") != std::string::npos);
        auto [rc_sh_soft, out_sh] = eval_ver(shallow, "0.1.0-unstable", "", false);
        assert(rc_sh_soft == 0 && field(out_sh, "deb") == "0.1.0~unstable");

        if (df::run_process({"dpkg", "--version"}).exit_code == 0) {
            assert(df::run_process({"dpkg", "--compare-versions", deb1, "lt", deb2}).exit_code == 0);
            assert(df::run_process({"dpkg", "--compare-versions", deb2, "lt", "0.1.0"}).exit_code == 0);
        }
    }

    // Verify real Debian (.deb) package build and metadata when cpack and dpkg-deb are available.
    if (fs::is_regular_file(build / "CPackConfig.cmake") &&
        df::run_process({"cpack", "--version"}).exit_code == 0 &&
        df::run_process({"dpkg-deb", "--version"}).exit_code == 0) {
        fs::path cpack_out = stage / "cpack-out";
        fs::create_directories(cpack_out);
        auto pack = df::run_process({"cpack", "-G", "DEB", "--config",
                                     (build / "CPackConfig.cmake").string(), "-B", cpack_out.string()});
        assert(pack.exit_code == 0);
        fs::path deb_path;
        for (const auto &ent : fs::directory_iterator(cpack_out)) {
            if (ent.path().extension() == ".deb") {
                deb_path = ent.path();
                break;
            }
        }
        assert(!deb_path.empty() && fs::is_regular_file(deb_path));
        auto ctrl = df::run_process({"dpkg-deb", "-f", deb_path.string()});
        assert(ctrl.exit_code == 0);
        assert(ctrl.stdout_data.find("Package: " + name + "\n") != std::string::npos);
        assert(ctrl.stdout_data.find("Section: games\n") != std::string::npos);
        assert(ctrl.stdout_data.find("Priority: optional\n") != std::string::npos);
        assert(ctrl.stdout_data.find("Homepage: https://github.com/MoAttic/DutyFree2000\n") != std::string::npos);
        assert(ctrl.stdout_data.find("Recommends:") != std::string::npos);
        assert(ctrl.stdout_data.find("libwayland-client0") != std::string::npos);
        assert(ctrl.stdout_data.find("Shimmy") == std::string::npos);

        auto contents = df::run_process({"dpkg-deb", "-c", deb_path.string()});
        assert(contents.exit_code == 0);
        assert(contents.stdout_data.find("./usr/lib/games/" + name + "/launch") != std::string::npos);
        assert(contents.stdout_data.find("./usr/share/applications/" + name + ".desktop") != std::string::npos);
        assert(contents.stdout_data.find("./usr/share/icons/hicolor/1024x1024/apps/" + name + ".png") != std::string::npos);
        assert(contents.stdout_data.find("./usr/share/pixmaps/" + name + ".png") != std::string::npos);
        assert(contents.stdout_data.find("./usr/share/doc/" + name + "/copyright") != std::string::npos);
        assert(contents.stdout_data.find("disc.bin") == std::string::npos);
        assert(contents.stdout_data.find("SLUS_") == std::string::npos);
        assert(contents.stdout_data.find("SLES_") == std::string::npos);
#ifdef DF_HAS_STANDALONE_DEB
        assert(contents.stdout_data.find("./usr/lib/games/" + name + "/" + name) != std::string::npos);
        assert(contents.stdout_data.find("./usr/games/" + name + " -> ../lib/games/" + name + "/" + name) != std::string::npos);
#endif
    }


    // Verify Shimmy shared paths, uninstaller plan, and crash report helpers for DutyFree2000.
    {
        static constexpr const char *kKeep[] = {"memcards", "mods", "settings.json", "user"};
        ShimmyGameDescriptor desc{};
        desc.id = "dutyfree2000";
        desc.title = "DutyFree2000";
        desc.version = "0.1.0-unstable.1";
        desc.executable_name = "dutyfree2000";
        desc.accent_rgb = 0x2563eb;
        desc.preserved_user_paths = kKeep;
        desc.preserved_user_path_count = std::size(kKeep);
        desc.issue_url = "https://github.com/MoAttic/DutyFree2000/issues/new";
        desc.support_url = "https://ko-fi.com/moalawi";
        assert(std::string(shimmy_support_url(&desc)) == "https://ko-fi.com/moalawi");

        fs::path std_dir = stage / "shimmy-std";
        fs::path port_dir = stage / "shimmy-port";
        fs::create_directories(std_dir);
        fs::create_directories(port_dir);
        std::ofstream(std_dir / "version.txt") << "0.1.0-unstable.1\n";
        std::ofstream(port_dir / "portable.txt") << "portable\n";

        ShimmyPathEnv env{};
        std::string home = (stage / "home").string();
        env.home = home.c_str();
        ShimmyPaths std_paths{}, port_paths{};
        char err[256]{};
        assert(shimmy_paths_resolve_with(&desc, std_dir.c_str(), &env, &std_paths, err, sizeof(err)));
        assert(std_paths.mode == SHIMMY_INSTALL_STANDARD);
        assert(shimmy_paths_resolve_with(&desc, port_dir.c_str(), &env, &port_paths, err, sizeof(err)));
        assert(port_paths.mode == SHIMMY_INSTALL_PORTABLE);
        assert(std::string(port_paths.user_dir) == (port_dir / "user").string());

        ShimmyUninstallEnv uenv{};
        uenv.path_env = env;
        ShimmyUninstallPlan plan{};
        assert(shimmy_uninstall_plan(&desc, &port_paths, SHIMMY_UNINSTALL_KEEP_USER_DATA, &uenv, &plan, err, sizeof(err)));
        assert(plan.item_count > 0 && plan.preserved_count >= 1);

        const char *raw_crash =
            "format=shimmy-crash-1\n"
            "game_id=dutyfree2000\n"
            "title=DutyFree2000\n"
            "version=0.1.0-unstable.1\n"
            "platform=linux\n"
            "signal=11\n"
            "signal_name=SIGSEGV\n";
        ShimmyCrashRecord rec{};
        assert(shimmy_crash_parse_record(raw_crash, &rec));
        char report[4096]{}, link[4096]{};
        assert(shimmy_crash_format_report(&rec, &desc, "last line\n", report, sizeof(report)) > 0);
        assert(std::string(report).find("DutyFree2000") != std::string::npos);
        assert(std::string(report).find("Shimmy") == std::string::npos);
        assert(std::string(report).find("shimmy") == std::string::npos);
        assert(shimmy_crash_issue_link(&desc, &rec, report, 512, link, sizeof(link)));
        assert(std::string(link).find("https://github.com/MoAttic/DutyFree2000/issues/new?") == 0);
    }

    fs::remove_all(stage);
    return 0;
}
