// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include "toolkit_name.h"
#include <algorithm>
#include <cassert>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <shimmy/crash.h>
#include <shimmy/desktop.h>
#include <shimmy/paths.h>
#include <shimmy/uninstall.h>
#include <shimmy/wizard.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

static std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void assert_png_600x900(const std::string &bytes) {
    static constexpr unsigned char kHeader[24] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x02, 0x58, 0x00, 0x00, 0x03, 0x84,
    };
    assert(bytes.size() >= sizeof(kHeader));
    for (size_t i = 0; i < sizeof(kHeader); ++i) {
        assert(static_cast<unsigned char>(bytes[i]) == kHeader[i]);
    }
}

static void assert_streaming_json(const std::string &raw, const std::string &slug) {
    nlohmann::json app = nlohmann::json::parse(raw);
    assert(app.at("Name").get<std::string>() == "TimeSplitters");
    assert(app.at("Kind").get<std::string>() == "Program");
    assert(app.at("Instances").get<std::string>() == "Many");
    assert(app.at("HostGamepads").is_boolean() && app.at("HostGamepads").get<bool>());
    assert(!app.contains("Owner"));
    const auto &cmd = app.at("Command");
    assert(cmd.is_array() && cmd.size() == 1);
    assert(cmd.at(0).get<std::string>() == "/usr/lib/games/" + slug + "/launch");
    const std::string summary = app.at("Summary").get<std::string>();
    assert(!summary.empty() && summary.size() <= 400);
    assert(!names_toolkit(summary.c_str()));
    const auto &art = app.at("Art");
    assert(art.is_object() && art.size() == 1);
    assert(art.at("Portrait").get<std::string>() == "/usr/share/pixmaps/" + slug + "-cover.png");
}

static void verify_deb_variant(const fs::path &root, const fs::path &stage, const std::string &slug,
                               const std::string &streaming_apps_dir,
                               const std::string &expected_desktop_name) {
    fs::path var_root = stage / ("variant-" + slug);
    fs::path src = var_root / "src";
    fs::path bld = var_root / "bld";
    fs::path cpack_out = var_root / "cpack-out";
    fs::path extracted = var_root / "extracted";
    fs::remove_all(var_root);
    fs::create_directories(src);
    fs::create_directories(cpack_out);
    fs::create_directories(extracted);

    std::ofstream(src / "stub_game.cpp")
        << "#include <cstdio>\n#include <cstdlib>\n"
        << "int main(int argc, char **argv) {\n"
        << "  std::printf(\"%s\\n%s\\n%s\\n\", \"" << slug << "\","
        << "              std::getenv(\"XDG_CONFIG_HOME\") ? std::getenv(\"XDG_CONFIG_HOME\") : "
           "\"\","
        << "              std::getenv(\"XDG_DATA_HOME\") ? std::getenv(\"XDG_DATA_HOME\") : "
           "\"\");\n"
        << "  for (int i = 1; i < argc; ++i) std::printf(\"%s\\n\", argv[i]);\n"
        << "  return 0;\n}\n";

    std::ofstream(src / "CMakeLists.txt")
        << "cmake_minimum_required(VERSION 3.20)\n"
        << "project(df_pkg_variant LANGUAGES C CXX)\n"
        << "set(CMAKE_CXX_STANDARD 20)\n"
        << "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
        << "find_package(nlohmann_json REQUIRED)\n"
        << "function(dfs_house target)\n"
        << "endfunction()\n"
        << "add_library(dfs_standalone INTERFACE)\n"
        << "add_executable(dutyfree2000 stub_game.cpp)\n"
        << "set(DF_APP_VERSION \"0.1.0-unstable\")\n"
        << "set(DF_PACKAGING_ROOT \"" << root.string() << "\")\n"
        << "include(\"" << (root / "cmake/install.cmake").string() << "\")\n"
        << "include(\"" << (root / "cmake/package.cmake").string() << "\")\n";

    std::vector<std::string> cfg = {
        "cmake",
        "-S",
        src.string(),
        "-B",
        bld.string(),
        "-DDF_PACKAGE_SLUG=" + slug,
        "-DDF_STREAMING_APPS_DIR=" + streaming_apps_dir,
    };
    assert(df::run_process(cfg).exit_code == 0);
    assert(df::run_process({"cmake", "--build", bld.string(), "--parallel", "2"}).exit_code == 0);

    auto pack = df::run_process({"cpack", "-G", "DEB", "--config",
                                 (bld / "CPackConfig.cmake").string(), "-B", cpack_out.string()});
    assert(pack.exit_code == 0);

    fs::path deb_path;
    for (const auto &ent : fs::directory_iterator(cpack_out)) {
        if (ent.path().extension() == ".deb") {
            deb_path = ent.path();
            break;
        }
    }
    assert(!deb_path.empty() && fs::is_regular_file(deb_path));
    assert(deb_path.filename().string().rfind(slug + "_", 0) == 0);

    auto ctrl = df::run_process({"dpkg-deb", "-f", deb_path.string()});
    assert(ctrl.exit_code == 0);
    assert(ctrl.stdout_data.find("Package: " + slug + "\n") != std::string::npos);
    assert(ctrl.stdout_data.find("Section: games\n") != std::string::npos);
    assert(!names_toolkit(ctrl.stdout_data.c_str()));

    assert(df::run_process({"dpkg-deb", "-x", deb_path.string(), extracted.string()}).exit_code ==
           0);

    fs::path prog_dir = extracted / "usr/lib/games" / slug;
    fs::path launcher = prog_dir / "launch";
    fs::path game_bin = prog_dir / slug;
    fs::path games_link = extracted / "usr/games" / slug;
    fs::path desktop = extracted / "usr/share/applications" / (slug + ".desktop");
    fs::path cover = extracted / "usr/share/pixmaps" / (slug + "-cover.png");
    fs::path icon_pixmap = extracted / "usr/share/pixmaps" / (slug + ".png");
    fs::path icon_hicolor = extracted / "usr/share/icons/hicolor/1024x1024/apps" / (slug + ".png");
    fs::path copyright = extracted / "usr/share/doc" / slug / "copyright";

    assert(fs::is_regular_file(launcher) && access(launcher.c_str(), X_OK) == 0);
    assert(fs::is_regular_file(game_bin) && access(game_bin.c_str(), X_OK) == 0);
    assert(fs::is_symlink(games_link));
    assert(fs::read_symlink(games_link) == fs::path("../lib/games") / slug / slug);
    assert(fs::is_regular_file(desktop));
    assert(fs::is_regular_file(cover));
    assert(fs::is_regular_file(icon_pixmap));
    assert(fs::is_regular_file(icon_hicolor));
    assert(fs::is_regular_file(copyright));

    std::string cover_bytes = read_str(cover);
    assert_png_600x900(cover_bytes);
    assert(cover_bytes == read_str(root / "assets/dutyfree2000-cover.png"));

    std::string desk = read_str(desktop);
    assert(desk.find("Name=" + expected_desktop_name + "\n") != std::string::npos);
    assert(desk.find("Exec=/usr/lib/games/" + slug + "/launch\n") != std::string::npos);
    assert(desk.find("Icon=" + slug + "\n") != std::string::npos);
    assert(desk.find("Terminal=false\n") != std::string::npos);

    if (!streaming_apps_dir.empty()) {
        fs::path app_json = extracted / "usr/share" / streaming_apps_dir / (slug + ".json");
        assert(fs::is_regular_file(app_json));
        assert_streaming_json(read_str(app_json), slug);
    } else {
        for (const auto &ent : fs::recursive_directory_iterator(extracted)) {
            assert(ent.path().extension() != ".json");
        }
    }

    // Verify compiled slug launcher resolves sibling binary and normalizes XDG dirs to $HOME.
    fs::path fake_home = var_root / "home";
    fs::create_directories(fake_home);
    const std::string saved_home = std::getenv("HOME") ? std::getenv("HOME") : "";
    const std::string saved_cfg =
        std::getenv("XDG_CONFIG_HOME") ? std::getenv("XDG_CONFIG_HOME") : "";
    const std::string saved_data = std::getenv("XDG_DATA_HOME") ? std::getenv("XDG_DATA_HOME") : "";
    unsetenv("DUTYFREE2000_BIN");
    assert(setenv("HOME", fake_home.c_str(), 1) == 0);
    assert(setenv("XDG_CONFIG_HOME", (var_root / "iso-cfg").c_str(), 1) == 0);
    assert(setenv("XDG_DATA_HOME", (var_root / "iso-data").c_str(), 1) == 0);
    auto launch_res = df::run_process({launcher.string()});
    if (!saved_home.empty())
        setenv("HOME", saved_home.c_str(), 1);
    if (!saved_cfg.empty())
        setenv("XDG_CONFIG_HOME", saved_cfg.c_str(), 1);
    else
        unsetenv("XDG_CONFIG_HOME");
    if (!saved_data.empty())
        setenv("XDG_DATA_HOME", saved_data.c_str(), 1);
    else
        unsetenv("XDG_DATA_HOME");
    assert(launch_res.exit_code == 0);
    assert(launch_res.stdout_data == slug + "\n" + (fake_home / ".config").string() + "\n" +
                                         (fake_home / ".local/share").string() + "\n");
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
    // The five steps: Welcome, Parsing with its log, Options, Install, Complete.
    assert(state.step == SHIMMY_STEP_WELCOME && SHIMMY_STEP_COUNT == 5);
    assert(shimmy_wizard_go_next(&state) && state.step == SHIMMY_STEP_PARSING);
    assert(!shimmy_wizard_go_next(&state)); // Parsing must finish first
    assert(shimmy_wizard_parse_run(&state, nullptr, nullptr) && state.parse_complete);
    assert(shimmy_wizard_parse_percent(&state) == 100 && shimmy_wizard_rom_count(&state) == 1);
    assert(shimmy_wizard_rom_log_count(&state, 0) == SHIMMY_PARSE_PHASES);
    assert(shimmy_wizard_go_next(&state) && state.step == SHIMMY_STEP_OPTIONS);
    shimmy_wizard_set_destination(&state, "");
    assert(!shimmy_wizard_go_next(&state));
    shimmy_wizard_set_destination(&state, folder.c_str());
    assert(shimmy_wizard_go_back(&state) && state.step == SHIMMY_STEP_PARSING);
    assert(shimmy_wizard_go_next(&state) && state.step == SHIMMY_STEP_OPTIONS);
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
    assert(shimmy_desktop_format_exec("/usr/games/My Games/dutyfree2000", formatted,
                                      sizeof formatted, err, sizeof err));
    assert(shimmy_desktop_validate_clean_exec(formatted, err, sizeof err));
    assert(!shimmy_desktop_validate_clean_exec("/usr/games/dutyfree2000 --flag", err, sizeof err));
}

int main(int argc, char **argv) {
    assert(argc >= 3);
    fs::path root = fs::canonical(argv[1]);
    fs::path build = fs::canonical(argv[2]);

    test_wizard(build);
    const auto readme = read_str(root / "README.md");
    assert(readme.find("<img src=\"assets/dutyfree2000-title.png\"") != std::string::npos);
    assert(readme.find(
               "<sup>Free font by <a href=\"https://chequered.ink/\">Chequered Ink</a></sup>") !=
           std::string::npos);
    assert(readme.find("restored from the [*TimeSplitters* decompilation "
                       "effort](https://github.com/MoAttic/TimeSplittersDecomp)") !=
           std::string::npos);
    assert(readme.find("> [!TIP]") == std::string::npos);
    assert(readme.find("Install portable mode") == std::string::npos);
    for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
        if (it->path() == root / ".git" || it->path() == root / ".scratch") {
            it.disable_recursion_pending();
            continue;
        }
        auto ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return std::tolower(c); });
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
    for (auto binding : {"onPause = on_suspend;", "onStop = on_suspend;", "onResume = on_resume;",
                         "onDestroy = on_destroy;"})
        assert(registration.find(std::string("activity->callbacks->") + binding) !=
               std::string::npos);
    for (auto handler : {"on_suspend", "on_resume", "on_destroy"}) {
        auto start = activitySource.find(std::string("void ") + handler + "(ANativeActivity");
        assert(start < create);
        auto body = activitySource.substr(start, activitySource.find("\n}", start) - start);
        auto call = std::string(handler) == "on_resume" ? "audio_resume();" : "audio_suspend();";
        assert(body.find(std::string("dfs::sys::") + call) != std::string::npos);
    }
    auto setup = read_str(root / "packaging/native/setup.h");
    assert(setup.find("shimmy_installer_main") != std::string::npos);
    auto targets = read_str(root / "cmake/installer.cmake");
    assert(targets.find("shimmy_add_win32_manifest_and_icon") != std::string::npos);
    assert(targets.find("shimmy_add_run_bundle") != std::string::npos);
    // The Portable archive: build.cmake packs it with Shimmy and both workflows publish it.
    const auto build_cmake = read_str(root / "packaging/build.cmake");
    for (const char *needle : {"ShimmyPortableArchive.cmake", "shimmy_portable_archive_build",
                               "DF_PORTABLE_DIR", "NAME_CASE lower", "packaging/PORTABLE.txt"})
        assert(build_cmake.find(needle) != std::string::npos);
    // Scratch use: the presets share the dependency sources, sanitize keeps line tables only, and
    // the packaging and the joined gate delete a build tree once nothing reads it.
    const auto presets = nlohmann::json::parse(read_str(root / "CMakePresets.json"));
    for (const auto &preset : presets.at("configurePresets")) {
        if (preset.contains("binaryDir"))
            assert(preset.at("cacheVariables").at("FETCHCONTENT_BASE_DIR") ==
                   "${sourceDir}/.scratch/deps");
        if (preset.at("name") == "sanitize")
            for (auto flags : {"CMAKE_C_FLAGS_DEBUG", "CMAKE_CXX_FLAGS_DEBUG"})
                assert(preset.at("cacheVariables").at(flags) == "-gline-tables-only -O1");
    }
    for (const char *needle :
         {"df_prune_tree(\"${work_dir}/runtime\"", "file(REMOVE_RECURSE \"${work_dir}/setup\")"})
        assert(build_cmake.find(needle) != std::string::npos);
    // This build tree holds the objects of its dependencies, not the shared source folder.
    assert(fs::exists(build / "_deps/joltphysics-build/CMakeFiles"));
    const auto gate = read_str(root / "ci/gate.sh");
    for (const char *needle : {"sanitize llvm-debug default headless tidy",
                               "rm -rf \".scratch/$preset\"", "-DDF_PLATFORM=linux"})
        assert(gate.find(needle) != std::string::npos);
    const auto ci = read_str(root / ".github/workflows/ci.yml");
    for (const char *needle :
         {"-DDF_PORTABLE_DIR=", "windows-x86_64-portable.zip", "linux-x86_64-portable.tar.gz"})
        assert(ci.find(needle) != std::string::npos);
    const auto release = read_str(root / ".github/workflows/release.yml");
    for (const char *needle :
         {"windows-x86_64-portable.zip", "linux-x86_64-portable.tar.gz", "dist/*.zip",
          "dist/*.tar.gz", "attest-build-provenance", "SHA256SUMS"})
        assert(release.find(needle) != std::string::npos);
    assert(release.find("release scan") != std::string::npos);
    auto shimmy_cmake = read_str(root / "cmake/shimmy.cmake");
    assert(shimmy_cmake.find("shimmy_patch_sdl3_wayland") != std::string::npos);
    for (const auto &file : fs::directory_iterator(root / "packaging/windows")) {
        assert(file.path().extension() != ".rc");
        assert(file.path().extension() != ".manifest");
    }

    nlohmann::json port = nlohmann::json::parse(read_str(root / "port.json"));
    std::string name = DF_PACKAGE_SLUG;
    std::string streaming_apps_dir = DF_STREAMING_APPS_DIR;
    std::string expected_desktop_name = (name == "timesplitters")
                                            ? port.at("install").at("title").get<std::string>()
                                            : port.at("install").at("product").get<std::string>();

    assert_png_600x900(read_str(root / "assets/dutyfree2000-cover.png"));

    fs::path stage = build / "df-packaging-stage-test";
    fs::remove_all(stage);
    fs::create_directories(stage);

    assert(df::run_process({"cmake", "--install", build.string(), "--component", "deb", "--prefix",
                            stage.string()})
               .exit_code == 0);

    fs::path prog_dir = stage / "lib/games" / name;
    fs::path launcher = prog_dir / "launch";
    fs::path desktop = stage / "share/applications" / (name + ".desktop");
    fs::path icon_hicolor = stage / "share/icons/hicolor/1024x1024/apps" / (name + ".png");
    fs::path icon_pixmap = stage / "share/pixmaps" / (name + ".png");
    fs::path cover_pixmap = stage / "share/pixmaps" / (name + "-cover.png");
    fs::path docs = stage / "share/doc" / name;

    std::set<fs::path> expected = {
        launcher,
        prog_dir / "VERSION",
        prog_dir / "LICENSE",
        prog_dir / "THIRD_PARTY.txt",
        prog_dir / "README.md",
        desktop,
        icon_hicolor,
        icon_pixmap,
        cover_pixmap,
        docs / "copyright",
        docs / "README.md",
        docs / "LICENSE",
        docs / "THIRD_PARTY.txt",
    };
    if (!streaming_apps_dir.empty()) {
        expected.insert(stage / "share" / streaming_apps_dir / (name + ".json"));
    }
#ifdef DF_HAS_STANDALONE_DEB
    fs::path game_bin = prog_dir / name;
    fs::path games_link = stage / "games" / name;
    expected.insert(game_bin);
    expected.insert(games_link);
#endif
    std::set<fs::path> actual;
    for (const auto &ent : fs::recursive_directory_iterator(stage)) {
        if (!ent.is_directory() || ent.is_symlink())
            actual.insert(ent.path());
    }
    assert(actual == expected);

#ifdef DF_HAS_STANDALONE_DEB
    assert(access(game_bin.c_str(), X_OK) == 0);
    assert(fs::is_symlink(games_link));
    assert(fs::read_symlink(games_link) == fs::path("../lib/games") / name / name);
#endif

    assert(read_str(docs / "copyright") == read_str(root / "packaging/linux/copyright"));
    assert(read_str(icon_hicolor) == read_str(root / "assets/dutyfree2000-game-icon.png"));
    assert(read_str(icon_pixmap) == read_str(root / "assets/dutyfree2000-game-icon.png"));
    assert(read_str(cover_pixmap) == read_str(root / "assets/dutyfree2000-cover.png"));
    assert_png_600x900(read_str(cover_pixmap));
    if (!streaming_apps_dir.empty()) {
        assert_streaming_json(read_str(stage / "share" / streaming_apps_dir / (name + ".json")),
                              name);
    }
    for (const char *f : {"LICENSE", "README.md"}) {
        assert(read_str(docs / f) == read_str(root / f));
        assert(read_str(prog_dir / f) == read_str(root / f));
    }
    for (const fs::path &folder : {docs, prog_dir})
        assert(read_str(folder / "THIRD_PARTY.txt") ==
               read_str(root / "packaging/THIRD_PARTY.txt"));
    assert(!read_str(prog_dir / "VERSION").empty());

    std::string copyright_txt = read_str(docs / "copyright");
    assert(copyright_txt.find(
               "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/") !=
           std::string::npos);
    assert(copyright_txt.find("License: GPL-3.0-or-later") != std::string::npos);

    std::string lic = read_str(docs / "LICENSE");
    assert(lic.find("Version 3, 29 June 2007") != std::string::npos &&
           lic.find("END OF TERMS AND CONDITIONS") != std::string::npos);

    std::string desk = read_str(desktop);
    assert(desk.find("Type=Application") != std::string::npos);
    assert(desk.find("Name=" + expected_desktop_name) != std::string::npos);
    assert(desk.find("GenericName=Game") != std::string::npos);
    assert(desk.find("Exec=/usr/lib/games/" + name + "/launch") != std::string::npos);
    assert(desk.find("Icon=" + name) != std::string::npos);
    assert(desk.find("Terminal=false") != std::string::npos);

    assert(access(launcher.c_str(), X_OK) == 0);
    assert(df::run_process({launcher.string(), "--help"}).exit_code == 0);
    assert(df::run_process({launcher.string(), stage.string()}).exit_code == 2);

    // Exercise actual launcher execv using tiny compiled helpers (zero shell!).
    for (const char *d : {"build/rt", "user", "run"})
        fs::create_directories(stage / d);
    fs::path stub_src = stage / "echo_args.cpp";
    fs::path program = stage / "build/rt/dutyfree2000";
    // The stub prints the working folder and how many TS_ variables the launcher handed down.
    std::ofstream(stub_src) << "#include <cstdio>\n#include <cstring>\n#include <unistd.h>\n"
                            << "extern char **environ;\n"
                            << "int main(int argc, char **argv) {\n"
                            << "  char cwd[4096]; if (!getcwd(cwd, sizeof cwd)) return 1;\n"
                            << "  int ts_vars = 0;\n"
                            << "  for (char **e = environ; *e; ++e)\n"
                            << "    if (!std::strncmp(*e, \"TS_\", 3)) ++ts_vars;\n"
                            << "  std::printf(\"%s\\n%d\\n\", cwd, ts_vars);\n"
                            << "  for (int i = 1; i < argc; ++i) std::printf(\"%s\\n\", argv[i]);\n"
                            << "  return 0;\n}\n";
    assert(df::run_process({"g++", "-std=c++20", stub_src.string(), "-o", program.string()})
               .exit_code == 0);
    std::ofstream(stage / "user/version.json") << "{\"disc_id\":\"test.elf\"}";
    fs::path f_elf = stage / "user/test.elf";
    fs::path f_tab = stage / "build/syscalls.tsv";
    fs::path f_disc = stage / "user/disc.bin";
    for (const auto &p : {f_elf, f_tab, f_disc})
        std::ofstream(p) << "x";

    auto res = df::run_process({launcher.string(), stage.string()});
    assert(res.exit_code == 0);
    std::string expected_out = (stage / "run").string() + "\n0\n" + f_elf.string() + "\n" +
                               f_tab.string() + "\n" + f_disc.string() + "\n";
    assert(res.stdout_data == expected_out);

    // Exercise installed desktop launcher mode: normalizes XDG dirs to $HOME and forwards args to
    // DUTYFREE2000_BIN.
    {
        fs::path xdg_src = stage / "echo_xdg.cpp";
        fs::path xdg_bin = stage / "echo_xdg";
        fs::path fake_home = stage / "xdg-home";
        fs::create_directories(fake_home);
        std::ofstream(xdg_src)
            << "#include <cstdio>\n#include <cstdlib>\n"
            << "int main(int argc, char **argv) {\n"
            << "  std::printf(\"%s\\n%s\\n\", std::getenv(\"XDG_CONFIG_HOME\") ? "
               "std::getenv(\"XDG_CONFIG_HOME\") : \"\","
            << "              std::getenv(\"XDG_DATA_HOME\") ? std::getenv(\"XDG_DATA_HOME\") : "
               "\"\");\n"
            << "  for (int i = 1; i < argc; ++i) std::printf(\"%s\\n\", argv[i]);\n"
            << "  return 0;\n}\n";
        assert(df::run_process({"g++", "-std=c++20", xdg_src.string(), "-o", xdg_bin.string()})
                   .exit_code == 0);
        const std::string saved_home = std::getenv("HOME") ? std::getenv("HOME") : "";
        const std::string saved_cfg =
            std::getenv("XDG_CONFIG_HOME") ? std::getenv("XDG_CONFIG_HOME") : "";
        const std::string saved_data =
            std::getenv("XDG_DATA_HOME") ? std::getenv("XDG_DATA_HOME") : "";
        assert(setenv("HOME", fake_home.c_str(), 1) == 0);
        assert(setenv("XDG_CONFIG_HOME", (stage / "isolated-cfg").c_str(), 1) == 0);
        assert(setenv("XDG_DATA_HOME", (stage / "isolated-data").c_str(), 1) == 0);
        assert(setenv("DUTYFREE2000_BIN", xdg_bin.c_str(), 1) == 0);
        auto xdg_res = df::run_process({launcher.string(), "--probe-arg"});
        unsetenv("DUTYFREE2000_BIN");
        if (!saved_home.empty())
            setenv("HOME", saved_home.c_str(), 1);
        if (!saved_cfg.empty())
            setenv("XDG_CONFIG_HOME", saved_cfg.c_str(), 1);
        else
            unsetenv("XDG_CONFIG_HOME");
        if (!saved_data.empty())
            setenv("XDG_DATA_HOME", saved_data.c_str(), 1);
        else
            unsetenv("XDG_DATA_HOME");
        assert(xdg_res.exit_code == 0);
        assert(xdg_res.stdout_data == (fake_home / ".config").string() + "\n" +
                                          (fake_home / ".local/share").string() +
                                          "\n--probe-arg\n");
    }

    // Verify monotonic Debian version ordering in cmake/package_version.cmake.
    {
        fs::path vrepo = stage / "ver-repo";
        fs::create_directories(vrepo);
        assert(df::run_process({"git", "init", "-q", "-b", "main", vrepo.string()}).exit_code == 0);
        auto git_commit = [&](const std::string &content) {
            std::ofstream(vrepo / "file.txt", std::ios::app) << content << "\n";
            assert(df::run_process({"git", "-C", vrepo.string(), "add", "file.txt"}).exit_code ==
                   0);
            assert(df::run_process({"git", "-C", vrepo.string(), "-c", "user.name=test", "-c",
                                    "user.email=test@example.invalid", "commit", "-qm", "change"})
                       .exit_code == 0);
        };
        auto eval_ver = [&](const fs::path &repo, const std::string &base,
                            const std::string &override_ver, bool require_git = false) {
            fs::path out = stage / "ver.out";
            fs::remove(out);
            std::vector<std::string> cmd = {
                "cmake",
                "-DSOURCE=" + repo.string(),
                "-DVERSION=" + base,
                "-DOVERRIDE=" + override_ver,
                "-DOUT=" + out.string(),
            };
            if (require_git)
                cmd.push_back("-DDF_REQUIRE_GIT_VERSION=ON");
            cmd.push_back("-P");
            cmd.push_back((root / "cmake/package_version.cmake").string());
            auto r = df::run_process(cmd);
            return std::pair<int, std::string>{r.exit_code,
                                               r.exit_code == 0 ? read_str(out) : r.stderr_data};
        };
        auto field = [](const std::string &text, const std::string &key) {
            std::string prefix = key + "=";
            auto pos = text.find(prefix);
            assert(pos != std::string::npos);
            auto end = text.find('\n', pos);
            return text.substr(pos + prefix.size(), end == std::string::npos
                                                        ? std::string::npos
                                                        : end - pos - prefix.size());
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
        assert(rc_ov == 0 && field(out_ov, "version") == "1.0.0-rc.1" &&
               field(out_ov, "deb") == "1.0.0~rc.1");

        assert(df::run_process({"git", "-C", vrepo.string(), "tag", "v0.1.0"}).exit_code == 0);
        auto [rc_tag, out_tag] = eval_ver(vrepo, "0.1.0-unstable", "");
        assert(rc_tag == 0 && field(out_tag, "version") == "0.1.0" &&
               field(out_tag, "deb") == "0.1.0");

        fs::path shallow = stage / "ver-shallow";
        assert(df::run_process({"git", "clone", "-q", "--depth", "1", "file://" + vrepo.string(),
                                shallow.string()})
                   .exit_code == 0);
        auto [rc_sh_strict, err_sh] = eval_ver(shallow, "0.1.0-unstable", "", true);
        assert(rc_sh_strict != 0 && err_sh.find("shallow clone") != std::string::npos);
        auto [rc_sh_soft, out_sh] = eval_ver(shallow, "0.1.0-unstable", "", false);
        assert(rc_sh_soft == 0 && field(out_sh, "deb") == "0.1.0~unstable");

        if (df::run_process({"dpkg", "--version"}).exit_code == 0) {
            assert(df::run_process({"dpkg", "--compare-versions", deb1, "lt", deb2}).exit_code ==
                   0);
            assert(df::run_process({"dpkg", "--compare-versions", deb2, "lt", "0.1.0"}).exit_code ==
                   0);
        }
    }

    // Verify real Debian (.deb) package build and metadata when cpack and dpkg-deb are available.
    if (fs::is_regular_file(build / "CPackConfig.cmake") &&
        df::run_process({"cpack", "--version"}).exit_code == 0 &&
        df::run_process({"dpkg-deb", "--version"}).exit_code == 0) {
        fs::path cpack_out = stage / "cpack-out";
        fs::create_directories(cpack_out);
        auto pack =
            df::run_process({"cpack", "-G", "DEB", "--config",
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
        assert(ctrl.stdout_data.find("Homepage: https://github.com/MoAttic/DutyFree2000\n") !=
               std::string::npos);
        assert(ctrl.stdout_data.find("Recommends:") != std::string::npos);
        assert(ctrl.stdout_data.find("libwayland-client0") != std::string::npos);
        assert(!names_toolkit(ctrl.stdout_data.c_str()));

        auto contents = df::run_process({"dpkg-deb", "-c", deb_path.string()});
        assert(contents.exit_code == 0);
        assert(contents.stdout_data.find("./usr/lib/games/" + name + "/launch") !=
               std::string::npos);
        assert(contents.stdout_data.find("./usr/share/applications/" + name + ".desktop") !=
               std::string::npos);
        assert(contents.stdout_data.find("./usr/share/icons/hicolor/1024x1024/apps/" + name +
                                         ".png") != std::string::npos);
        assert(contents.stdout_data.find("./usr/share/pixmaps/" + name + ".png") !=
               std::string::npos);
        assert(contents.stdout_data.find("./usr/share/pixmaps/" + name + "-cover.png") !=
               std::string::npos);
        if (!streaming_apps_dir.empty()) {
            assert(contents.stdout_data.find("./usr/share/" + streaming_apps_dir + "/" + name +
                                             ".json") != std::string::npos);
        }
        assert(contents.stdout_data.find("./usr/share/doc/" + name + "/copyright") !=
               std::string::npos);
        assert(contents.stdout_data.find("disc.bin") == std::string::npos);
        assert(contents.stdout_data.find("SLUS_") == std::string::npos);
        assert(contents.stdout_data.find("SLES_") == std::string::npos);
#ifdef DF_HAS_STANDALONE_DEB
        assert(contents.stdout_data.find("./usr/lib/games/" + name + "/" + name) !=
               std::string::npos);
        assert(contents.stdout_data.find("./usr/games/" + name + " -> ../lib/games/" + name + "/" +
                                         name) != std::string::npos);
#endif

        // Verify both default dutyfree2000 (empty DF_STREAMING_APPS_DIR) and timesplitters Arcade
        // door DEB builds.
        verify_deb_variant(root, stage, "dutyfree2000", "", "DutyFree2000");
        verify_deb_variant(root, stage, "timesplitters", "streaming-apps/apps", "TimeSplitters");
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
        assert(
            shimmy_paths_resolve_with(&desc, std_dir.c_str(), &env, &std_paths, err, sizeof(err)));
        assert(std_paths.mode == SHIMMY_INSTALL_STANDARD);
        assert(shimmy_paths_resolve_with(&desc, port_dir.c_str(), &env, &port_paths, err,
                                         sizeof(err)));
        assert(port_paths.mode == SHIMMY_INSTALL_PORTABLE);
        assert(std::string(port_paths.user_dir) == (port_dir / "user").string());

        ShimmyUninstallEnv uenv{};
        uenv.path_env = env;
        ShimmyUninstallPlan plan{};
        assert(shimmy_uninstall_plan(&desc, &port_paths, SHIMMY_UNINSTALL_KEEP_USER_DATA, &uenv,
                                     &plan, err, sizeof(err)));
        assert(plan.item_count > 0 && plan.preserved_count >= 1);

        const char *raw_crash = "format=shimmy-crash-1\n"
                                "game_id=dutyfree2000\n"
                                "title=DutyFree2000\n"
                                "version=0.1.0-unstable.1\n"
                                "build_commit=6c759367\n"
                                "platform=linux\n"
                                "arch=x86_64\n"
                                "signal=11\n"
                                "signal_name=SIGSEGV\n"
                                "program_counter=0x0000000000000000\n"
                                "stack_pointer=0x00007fff00001000\n"
                                "module_base=0x0000555500000000\n"
                                "reg=RIP=0x0000000000000000\n"
                                "reg=RSP=0x00007fff00001000\n"
                                "stack_word=0x0000555500001234 dutyfree2000+0x1234\n"
                                "backtrace=0x0000000000000000\n"
                                "backtrace=0x0000555500001234 dutyfree2000+0x1234\n"
                                "module=0x0000555500000000 0x100000 dutyfree2000\n"
                                "end=1\n";
        ShimmyCrashRecord rec{};
        assert(shimmy_crash_parse_record(raw_crash, &rec));
        assert(std::string(rec.build_commit) == "6c759367");
        assert(rec.has_stack_pointer && rec.stack_pointer == 0x00007fff00001000ULL);
        assert(rec.register_count == 2 && std::string(rec.registers[0].name) == "RIP");
        assert(rec.stack_word_count == 1 && rec.stack_words[0].resolved);
        assert(std::string(rec.stack_words[0].module_name) == "dutyfree2000");
        assert(rec.stack_words[0].module_offset == 0x1234ULL);
        assert(rec.backtrace_count == 2 && rec.backtrace[1].resolved);
        assert(rec.module_count == 1 && std::string(rec.modules[0].name) == "dutyfree2000");
        char report[8192]{}, link[4096]{};
        assert(shimmy_crash_format_report(&rec, &desc, "last line\n", report, sizeof(report)) > 0);
        const std::string report_str(report);
        assert(report_str.find("DutyFree2000") != std::string::npos);
        assert(report_str.find("Build commit: 6c759367\n") != std::string::npos);
        assert(report_str.find("\nRegisters:\n") != std::string::npos);
        assert(report_str.find("RIP") != std::string::npos);
        assert(report_str.find("\nStack words (from SP):\n") != std::string::npos);
        assert(report_str.find("dutyfree2000+0x1234") != std::string::npos);
        assert(report_str.find("\nBacktrace:\n") != std::string::npos);
        assert(report_str.find("\nLoaded modules:\n") != std::string::npos);
        assert(!names_toolkit(report_str.c_str()));
        assert(shimmy_crash_issue_link(&desc, &rec, report, 512, link, sizeof(link)));
        assert(std::string(link).find("https://github.com/MoAttic/DutyFree2000/issues/new?") == 0);

        ShimmyCrashModule live_mods[SHIMMY_CRASH_MAX_MODULES]{};
        const size_t live_mod_count =
            shimmy_crash_collect_modules(live_mods, SHIMMY_CRASH_MAX_MODULES);
        assert(live_mod_count > 0);
        uint64_t live_bt[SHIMMY_CRASH_MAX_BACKTRACE]{};
        const size_t live_bt_count =
            shimmy_crash_capture_backtrace(live_bt, SHIMMY_CRASH_MAX_BACKTRACE);
        assert(live_bt_count >= 1);
        bool resolved_live_frame = false;
        for (size_t i = 0; i < live_bt_count; ++i) {
            ShimmyCrashResolvedAddr frame{};
            if (shimmy_crash_resolve_address(live_bt[i], live_mods, live_mod_count, &frame))
                resolved_live_frame = true;
        }
        assert(resolved_live_frame);
    }

    fs::remove_all(stage);
    return 0;
}
