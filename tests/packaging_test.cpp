// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher of a system package, and the package rules of the repository. The launcher runs in
// this process against a fake host and a fake exec. The repository files are compiled in, and no
// build tool, package tool or program starts.
#include "committed_release.h"
#include "dfs_check.h"
#include "fakes/fake_host.h"
#include "launch.h"
#include "launch_process.h"
#include "toolkit_name.h"
#include <cstring>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

using dfs::test::committed;

/** The process of the fake launcher, and the program it started. */
struct FakeProcess {
    std::map<std::string, std::string> env;
    fs::path self = "/usr/lib/games/dutyfree2000/launch";
    std::set<fs::path> may_run;
    std::vector<std::string> started;
    bool exec_fails = false;
} g_process;

/** Stands for the replacement of the process by the program it starts. */
struct Replaced {};

struct Launched {
    int status = -1;
    std::vector<std::string> command;
    std::string out, err;
};

Launched launch(std::vector<std::string> words, const std::string &typed = "") {
    words.insert(words.begin(), "launch");
    std::vector<char *> argv;
    for (auto &word : words)
        argv.push_back(word.data());
    argv.push_back(nullptr);
    std::ostringstream out, err;
    std::istringstream in(typed);
    auto *old_out = std::cout.rdbuf(out.rdbuf());
    auto *old_err = std::cerr.rdbuf(err.rdbuf());
    auto *old_in = std::cin.rdbuf(in.rdbuf());
    std::cin.clear();
    g_process.started.clear();
    Launched result;
    try {
        result.status = df::launcher::run(static_cast<int>(words.size()), argv.data());
    } catch (const Replaced &) {
        result.command = g_process.started;
    }
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    std::cin.rdbuf(old_in);
    result.out = out.str();
    result.err = err.str();
    return result;
}

void fresh() {
    fake_disk().clear();
    g_process = {};
}

/** A version directory as df_tool build leaves it. */
void put_version_folder() {
    fake_disk().put("/work/user/version.json", "{\"disc_id\":\"test.elf\"}");
    for (const char *file :
         {"user/test.elf", "user/disc.bin", "build/syscalls.tsv", "build/rt/dutyfree2000"})
        fake_disk().put(fs::path("/work") / file, "x");
    fake_disk().make_folder("/work/run");
}

void the_installed_game_is_started_with_the_user_folders() {
    fresh();
    fake_disk().put("/usr/lib/games/dutyfree2000/dutyfree2000", "game");
    g_process.may_run = {"/usr/lib/games/dutyfree2000/dutyfree2000"};
    g_process.env = {{"HOME", "/home/p"}, {"XDG_DATA_HOME", "/isolated"}};
    for (const std::vector<std::string> &words : {std::vector<std::string>{},
                                                  {"--no-dialog"},
                                                  {"--disc", "/a.iso"},
                                                  {"--disc=/a.iso"},
                                                  {"--mod", "night"}}) {
        const auto result = launch(words);
        std::vector<std::string> want{"/usr/lib/games/dutyfree2000/dutyfree2000"};
        want.insert(want.end(), words.begin(), words.end());
        CHECK(result.command == want);
        CHECK(g_process.env["XDG_CONFIG_HOME"] == "/home/p/.config");
        CHECK(g_process.env["XDG_DATA_HOME"] == "/home/p/.local/share");
    }
    // The system path is the second place, and a file nobody may run is no game.
    g_process.may_run = {"/usr/games/dutyfree2000"};
    fake_disk().put("/usr/games/dutyfree2000", "game");
    CHECK((launch({}).command == std::vector<std::string>{"/usr/games/dutyfree2000"}));
}

void the_override_names_the_game_and_gets_every_argument() {
    fresh();
    g_process.env = {{"HOME", "/home/p"}, {"DUTYFREE2000_BIN", "/dev/game"}};
    CHECK(
        (launch({"--probe-arg"}).command == std::vector<std::string>{"/dev/game", "--probe-arg"}));
    g_process.exec_fails = true;
    const auto failed = launch({});
    CHECK(failed.status == 2 && failed.err.find("Failed to launch /dev/game") != std::string::npos);
}

void a_version_folder_is_started_from_its_run_folder() {
    fresh();
    put_version_folder();
    g_process.env = {{"TS_ELF", "stale"}};
    const auto result = launch({"/work"});
    CHECK((result.command ==
           std::vector<std::string>{"/work/build/rt/dutyfree2000", "/work/user/test.elf",
                                    "/work/build/syscalls.tsv", "/work/user/disc.bin"}));
    CHECK(fake_disk().working == "/work/run");
    fake_disk().put("/media/other.iso", "x");
    const auto named = launch({"/work", "/media/other.iso"});
    CHECK(named.command.size() == 4 && named.command[3] == "/media/other.iso");
    // Without arguments and without an installed game, both are asked for.
    const auto asked = launch({}, "/work\n");
    CHECK(asked.command.size() == 4);
}

void refusals_exit_2_with_their_reason() {
    fresh();
    const auto refused = [](const std::vector<std::string> &words, const char *reason,
                            const std::string &typed = "") {
        const auto result = launch(words, typed);
        CHECK(result.status == 2 && result.command.empty());
        CHECK(result.err.starts_with("dutyfree2000: error: "));
        CHECK(result.err.find(reason) != std::string::npos);
    };
    refused({"--bogus"}, "unrecognized option --bogus");
    refused({"a", "b", "c"}, "too many arguments");
    refused({}, "Missing version directory.");
    refused({"/work"}, "version.json");
    put_version_folder();
    fake_disk().put("/work/user/version.json", "not json");
    refused({"/work"}, "Check the output of df_tool build.");
    put_version_folder();
    fake_disk().files.erase("/work/build/syscalls.tsv");
    refused({"/work"}, "Missing /work/build/syscalls.tsv");
    put_version_folder();
    fake_disk().files.erase("/work/user/disc.bin");
    refused({"/work"}, "Missing disc image.");
    put_version_folder();
    fake_disk().remove_tree("/work/run");
    refused({"/work"}, "Cannot open run directory");

    const auto help = launch({"--help"});
    CHECK(help.status == 0 && help.out.starts_with("usage: dutyfree2000"));
}

bool holds(const std::string &text, const std::string &needle) {
    return text.find(needle) != std::string::npos;
}

std::string filled(std::string text, const std::string &name, const std::string &value) {
    for (size_t at = text.find(name); at != std::string::npos; at = text.find(name, at))
        text.replace(at, name.size(), value);
    return text;
}

void the_readme_credits_and_names_the_game() {
    const auto readme = committed("README.md");
    CHECK(holds(readme, "<img src=\"assets/dutyfree2000-title.png\""));
    CHECK(holds(readme,
                "<sup>Free font by <a href=\"https://chequered.ink/\">Chequered Ink</a></sup>"));
    CHECK(holds(readme, "restored from the [*TimeSplitters* decompilation "
                        "effort](https://github.com/MoAttic/TimeSplittersDecomp)"));
    CHECK(!holds(readme, "> [!TIP]"));
    CHECK(!holds(readme, "Install portable mode"));
}

void the_android_activity_pauses_audio_and_reads_a_pointer_for_the_support_screen_alone() {
    const auto source = committed("packaging/android/activity.cpp");
    CHECK(holds(source, "AINPUT_SOURCE_CLASS_JOYSTICK"));
    // The one reader of a finger position posts to the box, and reads nothing while it is shut.
    const auto gate = source.find("!dfs::sys::tap_box().is_open())");
    const auto forward = source.find("bool forward_touch(");
    const auto handler = source.find("bool handle_input(");
    CHECK(forward < gate && gate < handler);
    const auto post = source.find("void post_touch(");
    CHECK(post < forward);
    for (const char *read : {"AMotionEvent_getX(", "AMotionEvent_getY("}) {
        const auto at = source.find(read);
        CHECK(at > post && at < forward && source.find(read, at + 1) == std::string::npos);
    }
    const auto create = source.find("void ANativeActivity_onCreate(");
    CHECK(create != std::string::npos);
    if (create == std::string::npos)
        return;
    const auto registration = source.substr(create, source.find("\n}", create) - create);
    for (const char *binding : {"onPause = on_suspend;", "onStop = on_suspend;",
                                "onResume = on_resume;", "onDestroy = on_destroy;"})
        CHECK(holds(registration, std::string("activity->callbacks->") + binding));
    for (const std::string handler : {"on_suspend", "on_resume", "on_destroy"}) {
        const auto start = source.find("void " + handler + "(ANativeActivity");
        CHECK(start < create);
        if (start >= create)
            continue;
        const auto body = source.substr(start, source.find("\n}", start) - start);
        const std::string call = handler == "on_resume" ? "audio_resume();" : "audio_suspend();";
        CHECK(holds(body, "dfs::sys::" + call));
    }
}

void the_package_build_publishes_installers_and_archives() {
    CHECK(holds(committed("packaging/native/setup.h"), "shimmy_installer_main"));
    const auto targets = committed("cmake/installer.cmake");
    CHECK(holds(targets, "shimmy_add_win32_manifest_and_icon"));
    CHECK(holds(targets, "shimmy_add_run_bundle"));
    const auto build = committed("packaging/build.cmake");
    for (const char *needle :
         {"ShimmyPortableArchive.cmake", "shimmy_portable_archive_build", "DF_PORTABLE_DIR",
          "NAME_CASE lower", "packaging/PORTABLE.txt", "df_prune_tree(\"${work_dir}/runtime\"",
          "file(REMOVE_RECURSE \"${work_dir}/setup\")"})
        CHECK(holds(build, needle));
    CHECK(holds(committed("cmake/shimmy.cmake"), "shimmy_patch_sdl3_wayland"));
    const auto ci = committed(".github/workflows/ci.yml");
    for (const char *needle : {"-DDF_PORTABLE_DIR=", "ci/verify-dist.sh dist \"$file_ver\""})
        CHECK(holds(ci, needle));
    const auto verify = committed("ci/verify-dist.sh");
    for (const char *needle : {"-windows-x86_64-portable.zip", "-linux-x86_64-portable.tar.gz"})
        CHECK(holds(verify, needle));
    const auto release = committed(".github/workflows/release.yml");
    for (const char *needle :
         {"windows-x86_64-portable.zip", "linux-x86_64-portable.tar.gz", "dist/*.zip",
          "dist/*.tar.gz", "attest-build-provenance", "SHA256SUMS", "release scan"})
        CHECK(holds(release, needle));
}

void the_presets_share_sources_and_the_gate_prunes_trees() {
    const auto presets = nlohmann::json::parse(committed("CMakePresets.json"));
    for (const auto &preset : presets.at("configurePresets")) {
        if (preset.contains("binaryDir"))
            CHECK(preset.at("cacheVariables").at("FETCHCONTENT_BASE_DIR") ==
                  "${sourceDir}/.scratch/deps");
        if (preset.at("name") == "sanitize" || preset.at("name") == "tsan")
            for (auto flags : {"CMAKE_C_FLAGS_DEBUG", "CMAKE_CXX_FLAGS_DEBUG"})
                CHECK(preset.at("cacheVariables").at(flags) == "-gline-tables-only -O1");
    }
    const auto gate = committed("ci/gate.sh");
    for (const char *needle : {"sanitize tsan default headless tidy", "rm -rf \".scratch/$preset\"",
                               "-DDF_PLATFORM=linux"})
        CHECK(holds(gate, needle));
}

void assert_png_600x900(const std::string &bytes) {
    static constexpr unsigned char kHeader[24] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x02, 0x58, 0x00, 0x00, 0x03, 0x84,
    };
    CHECK(bytes.size() >= sizeof(kHeader) && !std::memcmp(bytes.data(), kHeader, sizeof(kHeader)));
}

void the_system_package_installs_its_files() {
    const auto install = committed("cmake/install.cmake");
    for (const char *needle :
         {"RENAME \"${dfs_package}\" COMPONENT deb", "RENAME launch COMPONENT deb",
          "file(CREATE_LINK \\\"../${_df_prog_deb}/${dfs_package}\\\"",
          "\"${_df_pkg_dir}/VERSION\" \"${DF_PACKAGING_ROOT}/LICENSE\"",
          "DESTINATION share/applications", "share/icons/hicolor/1024x1024/apps",
          "DESTINATION share/pixmaps RENAME \"${dfs_package}-cover.png\"",
          "DESTINATION \"share/${_df_streaming_apps_dir}\"", "packaging/linux/copyright",
          "DESTINATION \"share/doc/${dfs_package}\""})
        CHECK(holds(install, needle));
    CHECK(!holds(install, "disc.bin"));
    const auto package = committed("cmake/package.cmake");
    for (const char *needle :
         {"CPACK_DEBIAN_PACKAGE_SECTION games", "CPACK_DEBIAN_PACKAGE_PRIORITY optional",
          "CPACK_DEBIAN_PACKAGE_HOMEPAGE \"https://github.com/MoAttic/DutyFree2000\"",
          "CPACK_DEBIAN_PACKAGE_RECOMMENDS", "libwayland-client0"})
        CHECK(holds(package, needle));
    // A Debian version sorts a prerelease before its final and counts the commits of a checkout.
    const auto version = committed("cmake/package_version.cmake");
    for (const char *needle :
         {"set(version \"${CMAKE_MATCH_1}~${CMAKE_MATCH_2}\")",
          "set(${out} \"${base}+${count}.g${sha}\" PARENT_SCOPE)", "--is-shallow-repository",
          "is a shallow clone", "describe --tags --long --abbrev=7 --match \"v[0-9]*\" HEAD"})
        CHECK(holds(version, needle));

    const auto port = nlohmann::json::parse(committed("port.json")).at("install");
    CHECK(port.at("package") == "dutyfree2000" && port.at("product") == "DutyFree2000");
    CHECK(port.at("title") == "TimeSplitters");
    const auto desktop = committed("packaging/linux/app.desktop.in");
    for (const char *needle :
         {"Type=Application\n", "Name=@DF_DESKTOP_NAME@\n", "GenericName=Game\n",
          "Exec=/usr/lib/games/@DF_PACKAGE_SLUG@/launch\n", "Icon=@DF_PACKAGE_SLUG@\n",
          "Terminal=false\n"})
        CHECK(holds(desktop, needle));
    CHECK(!names_toolkit(desktop.c_str()));

    // The declaration of a streaming App, as the package fills it for the arcade door.
    auto declared = committed("packaging/linux/app.json.in");
    declared = filled(declared, "@DF_STREAMING_APP_NAME@", "TimeSplitters");
    declared = filled(declared, "@DF_PACKAGE_SLUG@", "timesplitters");
    const auto app = nlohmann::json::parse(declared);
    CHECK(app.at("Name") == "TimeSplitters" && app.at("Kind") == "Program");
    CHECK(app.at("Instances") == "Many" && app.at("HostGamepads") == true);
    CHECK(app.at("Category") == "Games");
    CHECK(!app.contains("Owner"));
    CHECK(app.at("Command") == nlohmann::json::array({"/usr/lib/games/timesplitters/launch"}));
    const std::string summary = app.at("Summary");
    CHECK(!summary.empty() && summary.size() <= 400 && !names_toolkit(summary.c_str()));
    CHECK(app.at("Art").size() == 1 &&
          app.at("Art").at("Portrait") == "/usr/share/pixmaps/timesplitters-cover.png");

    assert_png_600x900(committed("assets/dutyfree2000-cover.png"));
    const auto copyright = committed("packaging/linux/copyright");
    CHECK(holds(copyright,
                "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/"));
    CHECK(holds(copyright, "License: GPL-3.0-or-later"));
    const auto license = committed("LICENSE");
    CHECK(holds(license, "Version 3, 29 June 2007") &&
          holds(license, "END OF TERMS AND CONDITIONS"));
}

} // namespace

namespace df::process {
const char *env(const char *name) {
    const auto found = g_process.env.find(name);
    return found == g_process.env.end() ? nullptr : found->second.c_str();
}
bool set_env(const char *name, const std::string &value) {
    g_process.env[name] = value;
    return true;
}
bool executable(const fs::path &path) {
    return g_process.may_run.count(path) != 0;
}
fs::path self_path() {
    return g_process.self;
}
void exec(std::vector<std::string> args) {
    if (g_process.exec_fails)
        return;
    g_process.started = std::move(args);
    throw Replaced{};
}
} // namespace df::process

int main() {
    test_begin();
    the_installed_game_is_started_with_the_user_folders();
    the_override_names_the_game_and_gets_every_argument();
    a_version_folder_is_started_from_its_run_folder();
    refusals_exit_2_with_their_reason();
    the_readme_credits_and_names_the_game();
    the_android_activity_pauses_audio_and_reads_a_pointer_for_the_support_screen_alone();
    the_package_build_publishes_installers_and_archives();
    the_presets_share_sources_and_the_gate_prunes_trees();
    the_system_package_installs_its_files();
    return test_finish();
}
