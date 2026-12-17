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

    assert(df::run_process({"cmake", "--install", build.string(), "--prefix", stage.string()}).exit_code == 0);

    fs::path launcher = stage / "bin" / name;
    fs::path desktop = stage / "share/applications" / (name + ".desktop");
    fs::path docs = stage / "share/doc" / name;

    std::set<fs::path> expected = {
        launcher, desktop, docs / "README.md", docs / "LICENSE",
    };
    std::set<fs::path> actual;
    for (const auto &ent : fs::recursive_directory_iterator(stage)) {
        if (!ent.is_directory()) actual.insert(ent.path());
    }
    assert(actual == expected);

    assert(read_str(desktop) == read_str(root / "packaging/linux" / (name + ".desktop")));
    for (const char *f : {"LICENSE", "README.md"}) {
        assert(read_str(docs / f) == read_str(root / f));
    }

    std::string lic = read_str(docs / "LICENSE");
    assert(lic.find("Version 3, 29 June 2007") != std::string::npos &&
           lic.find("END OF TERMS AND CONDITIONS") != std::string::npos);

    std::string desk = read_str(desktop);
    assert(desk.find("Type=Application") != std::string::npos);
    assert(desk.find("Name=" + port.at("install").at("product").get<std::string>()) != std::string::npos);
    assert(desk.find("Exec=" + name) != std::string::npos);
    assert(desk.find("Terminal=true") != std::string::npos);

    assert(access(launcher.c_str(), X_OK) == 0);
    assert(df::run_process({launcher.string(), "--help"}).exit_code == 0);
    assert(df::run_process({launcher.string(), stage.string()}).exit_code == 2);

    // Exercise actual launcher execv using a tiny compiled helper (zero shell!).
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
