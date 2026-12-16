// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_recomp.h"
#include "df_release.h"
#include "df_versions.h"
#include "chd_fixture.h"
#include "../packaging/native/installer_version.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

std::vector<uint8_t> make_disc_image(const std::string &boot, const std::string &program, int mode,
                                     const std::string &asset_name = "MISC.PAK") {
    auto entry = [](const std::string &name, uint32_t sector, uint32_t size) {
        std::vector<uint8_t> d(33 + name.size(), 0);
        d[0] = static_cast<uint8_t>(d.size());
        put_u32(d, 2, sector);
        put_u32(d, 10, size);
        d[32] = static_cast<uint8_t>(name.size());
        std::memcpy(&d[33], name.data(), name.size());
        return d;
    };
    std::vector<std::vector<uint8_t>> blocks(22, std::vector<uint8_t>(2048, 0));
    const char magic[7] = {'\1', 'C', 'D', '0', '0', '1', '\1'};
    std::memcpy(blocks[16].data(), magic, 7);
    put_u32(blocks[16], 158, 17);
    put_u32(blocks[16], 166, 2048);

    auto r1 = entry(boot + ";1", 19, static_cast<uint32_t>(program.size()));
    auto r2 = entry("PAK", 18, 2048);
    std::memcpy(blocks[17].data(), r1.data(), r1.size());
    std::memcpy(blocks[17].data() + r1.size(), r2.data(), r2.size());

    auto pk = entry(asset_name + ";1", 20, 2050);
    std::memcpy(blocks[18].data(), pk.data(), pk.size());
    std::memcpy(blocks[19].data(), program.data(), program.size());
    std::memset(blocks[20].data(), 'a', 2048);
    blocks[21][0] = 'b';
    blocks[21][1] = 'c';

    std::vector<uint8_t> out;
    if (mode > 0) {
        size_t off = (mode == 1) ? 16 : 24;
        for (const auto &b : blocks) {
            std::vector<uint8_t> raw(2352, 0);
            raw[0] = 0;
            std::memset(&raw[1], 0xff, 10);
            raw[15] = static_cast<uint8_t>(mode);
            std::memcpy(&raw[off], b.data(), 2048);
            out.insert(out.end(), raw.begin(), raw.end());
        }
    } else {
        for (const auto &b : blocks) out.insert(out.end(), b.begin(), b.end());
    }
    return out;
}

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

int main(int argc, char **argv) {
    fs::path root = (argc > 1) ? fs::path(argv[1]) : fs::current_path();
    const std::string tag = "v1.2.3-rc.1";
    const std::vector<std::string> ordered{
        "0.1.0-1", "0.1.0-alpha", "0.1.0-beta", "0.1.0-beta.1", "0.1.0-beta.2",
        "0.1.0-beta.10", "0.1.0-rc.1", "0.1.0", "0.1.1", "0.10.0", "1.0.0"};
    for (size_t i = 0; i < ordered.size(); ++i)
        for (size_t j = 0; j < ordered.size(); ++j)
            assert(installer::compare(ordered[i], ordered[j]) == (i > j) - (i < j));
    assert(installer::compare("1.0.0+build.1", "1.0.0+build.2") == 0);
    assert(installer::compare("0.1.0-beta.01", "0.1.0") == 0);

    const auto title = read_str(root / "assets/dutyfree2000-title.png");
    assert(title.starts_with("\x89PNG\r\n\x1a\n"));
    assert(df::sha256_hex(title.data(), title.size()) ==
           "60c143ffdddbb48741cafe4319070ef33befeb39504ae8b160317eb78bf30012");

    const auto activity = read_str(root / "packaging/android/installer/SetupActivity.java");
    assert(activity.find(".logoAsset(\"dutyfree2000-logo.png\")") != std::string::npos);
    assert(read_str(root / "assets/dutyfree2000-game-icon.png").starts_with("\x89PNG\r\n\x1a\n"));

    // Metadata and tag validation.
    auto versions = df::load_versions(root / "data/versions.json");
    assert(versions.size() == 3 && versions[0].id == "us-2.0" && versions[1].id == "us-1.1" && versions[2].id == "eu");
    std::string inc = df::generate_versions_inc(versions);
    for (const auto &v : versions) {
        assert(inc.find(v.sha256) != std::string::npos);
        assert(inc.find(v.disc_id) != std::string::npos);
    }

    std::string manifest = read_str(root / "packaging/android/AndroidManifest.xml");
    assert(manifest.find("package=\"org.dutyfree2000.installer\"") != std::string::npos);
    assert(manifest.find("<package android:name=\"org.dutyfree2000\"") != std::string::npos);
    for (auto value : {"SetupActivity", "UninstallActivity", "REQUEST_INSTALL_PACKAGES", "REQUEST_DELETE_PACKAGES",
                       "ApkFileProvider", "Theme.Shimmy.DayNight", "android:grantUriPermissions=\"true\""})
        assert(manifest.find(value) != std::string::npos);
    manifest = read_str(root / "packaging/android/game/AndroidManifest.xml");
    assert(manifest.find("package=\"org.dutyfree2000\"") != std::string::npos);
    assert(manifest.find("uses-permission") == std::string::npos);
    for (auto value : {"GameActivity", "io.shimmy.installer.ShimmyCrashReportActivity",
                       "android:hasFragileUserData=\"true\"",
                       "Theme.Material.Light.NoActionBar", "android:extractNativeLibs=\"false\""})
        assert(manifest.find(value) != std::string::npos);
    assert(manifest.find("android.intent.action.MAIN") != std::string::npos);

    auto names = df::release_names(tag);
    assert(names["windows"] == "DutyFree2000Installer-1.2.3-rc.1-windows-x86_64.exe");
    assert(names["windows-portable"] == "DutyFree2000-1.2.3-rc.1-windows-x86_64-portable.zip");
    assert(names["linux"] == "DutyFree2000Installer-1.2.3-rc.1-linux-x86_64.run");
    assert(names["linux-portable"] == "DutyFree2000-1.2.3-rc.1-linux-x86_64-portable.tar.gz");
    assert(names["android"] == "DutyFree2000Installer-1.2.3-rc.1-android-arm64.apk");

    assert(df::release_version("nightly") == "nightly");
    assert(df::release_version("nightly-20240229") == "nightly-20240229");
    assert(df::release_version("v0.1.0-unstable.1") == "0.1.0-unstable.1");
    assert(df::release_version("v0.1.2") == "0.1.2");
    for (const char *bad : {"v1.0", "v01.0.1", "1.0.0", "nightly-20230229", "v1.0.0-rc.0", "../v1.2.3"}) {
        bool threw = false;
        try { (void)df::release_version(bad); } catch (const std::exception &) { threw = true; }
        assert(threw);
    }

    // Receipt and scanner verification.
    fs::path tmp = fs::current_path() / "df-installer-test";
    fs::remove_all(tmp);
    fs::path rel_dir = tmp / "dist";
    fs::create_directories(rel_dir);
    for (const auto &[plat, fname] : names) {
        (void)plat;
        std::ofstream(rel_dir / fname) << fname;
    }
    std::ofstream(rel_dir / "SHA256SUMS") << df::release_checksums(rel_dir, tag);

    int calls = 0;
    df::ClamRunner clean = [&](const std::vector<std::string> &args, const fs::path &) {
        ++calls;
        if (!args.empty() && args.back() == "--version") return df::ProcessResult{0, "ClamAV 1.4/test\n", ""};
        std::string out;
        for (const auto &a : args) {
            if (a.rfind("--", 0) != 0) out += a + ": OK\n";
        }
        return df::ProcessResult{0, out, ""};
    };
    std::string receipt = df::release_scan(rel_dir, tag, clean);
    assert(calls == 2 && receipt.find("  SHA256SUMS  OK\n") != std::string::npos);
    df::release_verify(rel_dir, tag, receipt);

    std::string notes = df::release_notes(
        rel_dir, tag, receipt,
        "https://github.com/MoAttic/DutyFree2000",
        "https://github.com/MoAttic/DutyFree2000/actions/runs/999",
        "- Test changelog entry\n");
    assert(notes.rfind("### Changelog\n", 0) == 0);
    auto badge_pos = notes.find("img.shields.io/badge/Virus_Scan-All_Files_Clean");
    assert(badge_pos != std::string::npos && badge_pos > notes.find("Test changelog entry"));
    assert(notes.find("https://github.com/MoAttic/DutyFree2000/actions/runs/999") != std::string::npos);
    assert(notes.find("| File | Scan | SHA-256 |") != std::string::npos);
    assert(notes.find("| Platform |") == std::string::npos);
    assert(notes.find("| [DutyFree2000Installer-1.2.3-rc.1-windows-x86_64.exe](") != std::string::npos);
    assert(notes.find("| [DutyFree2000-1.2.3-rc.1-windows-x86_64-portable.zip](") != std::string::npos);
    assert(notes.find("| [DutyFree2000Installer-1.2.3-rc.1-linux-x86_64.run](") != std::string::npos);
    assert(notes.find("| [DutyFree2000-1.2.3-rc.1-linux-x86_64-portable.tar.gz](") != std::string::npos);
    assert(notes.find("| [DutyFree2000Installer-1.2.3-rc.1-android-arm64.apk](") != std::string::npos);
    assert(notes.find("| [SHA256SUMS](") == std::string::npos);
    assert(notes.find("| Checksums |") == std::string::npos);
    assert(notes.find("\nScanned using [ClamAV](https://github.com/Cisco-Talos/clamav)\n") != std::string::npos);
    assert(notes.find("Scanned by ") == std::string::npos);
    assert(notes.find("definitions") == std::string::npos);
    assert(notes.find("### What's Changed") == std::string::npos);
    assert(notes.find("### Installers & Security Scan") == std::string::npos);
    assert(notes.find("<details>") == std::string::npos);
    assert(notes.find("(ClamAV)") == std::string::npos);
    assert(notes.find("local compilation") == std::string::npos);
    assert(notes.find("```") == std::string::npos);

    std::string init_notes = df::release_notes(
        rel_dir, tag, receipt,
        "https://github.com/MoAttic/DutyFree2000",
        "https://github.com/MoAttic/DutyFree2000/actions/runs/999",
        "");
    assert(init_notes.find("Initial release with standalone installers and portable archives for Windows, Linux, and Android.") != std::string::npos);

    auto expect_bad_receipt = [&](const std::string &bad) {
        bool threw = false;
        try { df::release_verify(rel_dir, tag, bad); } catch (const std::exception &) { threw = true; }
        assert(threw);
    };
    expect_bad_receipt("");
    { auto b = receipt; b.replace(b.find("OK"), 2, "FOUND"); expect_bad_receipt(b); }
    { auto b = receipt; b.replace(0, 6, "Unknown"); expect_bad_receipt(b); }
    { auto b = receipt; b.replace(b.find("SHA256SUMS"), 10, "another"); expect_bad_receipt(b); }
    { auto b = receipt; b.replace(b.find("  "), 2, " "); expect_bad_receipt(b); }

    std::ofstream(rel_dir / "debug.zip") << "extra";
    expect_bad_receipt(receipt);
    fs::remove(rel_dir / "debug.zip");

    std::ofstream(rel_dir / names["android"]) << "changed";
    expect_bad_receipt(receipt);
    std::ofstream(rel_dir / "SHA256SUMS") << df::release_checksums(rel_dir, tag);
    expect_bad_receipt(receipt);

    // Scanner failure modes.
    for (const char *bad_v : {"", "wrong: OK\n", "asset: FOUND\n", "asset: ERROR\n"}) {
        int step = 0;
        df::ClamRunner bad_clam = [&](const std::vector<std::string> &, const fs::path &) {
            return (step++ == 0) ? df::ProcessResult{0, "ClamAV 1\n", ""} : df::ProcessResult{0, bad_v, ""};
        };
        bool threw = false;
        try { (void)df::release_scan(rel_dir, tag, bad_clam); } catch (const std::exception &) { threw = true; }
        assert(threw);
    }

    // Native setup binary compilation and synthetic ISO/BIN extraction test.
    fs::path work = tmp / "extract";
    fs::create_directories(work);
    const struct { const char *key; } editions[] = {{"a"}, {"b"}};
    auto detect = [&] { return installer::detect(work, editions, "dutyfree2000", "0.1.0-beta.2"); };
    assert(detect().text.empty());
    fs::create_directory(work / "a");
    std::ofstream(work / "a/dutyfree2000") << "synthetic";
    assert(detect().text == "Detected unknown version, installing v0.1.0-beta.2" && detect().order == 0);
    std::ofstream(work / "a/version.txt") << "1.0.0\nextra";
    assert(detect().order == 0);
    std::ofstream(work / "a/version.txt") << "0.1.0-beta.1\r\n";
    assert(detect().text == "Detected v0.1.0-beta.1, installing v0.1.0-beta.2" && detect().order > 0);
    fs::create_directory(work / "b");
    std::ofstream(work / "b/version.json") << "{}";
    std::ofstream(work / "b/version.txt") << "0.1.0-beta.2";
    assert(detect().order == 0);
    std::ofstream(work / "b/version.txt") << "0.1.0";
    assert(detect().text == "Detected v0.1.0, installing v0.1.0-beta.2" && detect().order < 0);
    const std::string version_define = "-DDF_INSTALLER_VERSION=\"0.1.0-beta.2\"";
    auto synthetic = versions;
    for (auto &v : synthetic) {
        v.elf_size = v.id.size();
        v.sha256 = df::sha256_hex(v.id.data(), v.id.size());
        v.raw["elf_size"] = v.elf_size;
        v.raw["sha256"] = v.sha256;
    }
    std::ofstream(work / "versions.inc") << df::generate_versions_inc(synthetic);
    auto javac = df::run_process({"which", "javac"}, root);
    if (javac.exit_code == 0) {
        auto include = fs::canonical(javac.stdout_data.substr(0, javac.stdout_data.find('\n')))
                           .parent_path().parent_path() / "include";
        auto jni = df::run_process({"g++", "-std=c++20", "-fsyntax-only", "-Icode", "-Itools",
                                    "-I", work.string(), "-I", include.string(), "-I", (include / "linux").string(),
                                    "packaging/android/setup.cpp"}, root);
        if (jni.exit_code) std::cerr << jni.stderr_data;
        assert(jni.exit_code == 0);
    }
    fs::path hash_o = work / "hash.o";
    fs::path prog = work / "setup";
    auto lzma = (work / "LzmaDec.o").string();
    auto puff = (work / "puff.o").string();
    for (std::string name : {"LzmaDec", "puff"})
        assert(df::run_process({"gcc", "-c", "packaging/native/codecs/" + name + ".c",
                                "-o", (work / (name + ".o")).string()}, root).exit_code == 0);
    assert(df::run_process({"gcc", "-Icode", "-c", "code/qcommon/com_sha256.c", "-o", hash_o.string()}, root).exit_code == 0);
    std::ofstream(work / "dutyfree2000") << "synthetic runtime";
    assert(df::run_process({"objcopy", "-I", "binary", "-O", "elf64-x86-64", "-B", "i386:x86-64",
                            "--rename-section", ".data=.rodata,alloc,load,readonly,data,contents",
                            "dutyfree2000", "payload.o"}, work).exit_code == 0);
    auto setup_build = df::run_process(
        {"g++", "-std=c++20", version_define, "-Wl,-z,noexecstack", (work / "payload.o").string(),
         "-Wall", "-Wextra", "-Werror", "-Icode", "-I", work.string(),
         "packaging/linux/setup.cpp", "packaging/linux/runtime.cpp",
         "packaging/native/install.cpp", hash_o.string(), lzma, puff, "-o", prog.string()},
        root);
    if (setup_build.exit_code != 0) std::cerr << setup_build.stderr_data;
    assert(setup_build.exit_code == 0);

    // Exercise the desktop icon writer without opening a display.
    fs::copy_file(root / "assets/dutyfree2000-title.png", work / "dutyfree2000_title.png");
    assert(df::run_process({"objcopy", "-I", "binary", "-O", "elf64-x86-64", "-B", "i386:x86-64",
                            "dutyfree2000_title.png", "title_art.o"}, work).exit_code == 0);
    for (std::string kind : {"installer", "game"}) {
        fs::copy_file(root / "assets" / ("dutyfree2000-" + kind + "-icon.png"), work / (kind + ".png"));
        assert(df::run_process({"objcopy", "-I", "binary", "-O", "elf64-x86-64", "-B", "i386:x86-64",
                                kind + ".png", kind + ".o"}, work).exit_code == 0);
    }
    std::ofstream(work / "assets.inc") << "constexpr unsigned char kReadmeBytes[]{0}, kLicenseBytes[]{0};\n";
    auto uninstall = work / "uninstaller";
    auto compiled = df::run_process({"g++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
        "-I", work.string(), "packaging/linux/uninstall.cpp", "-lX11", "-o", uninstall.string()}, root);
    if (compiled.exit_code) std::cerr << compiled.stderr_data;
    assert(compiled.exit_code == 0);
    assert(df::run_process({"objcopy", "-I", "binary", "-O", "elf64-x86-64", "-B", "i386:x86-64",
                            "uninstaller", "uninstall.o"}, work).exit_code == 0);
    auto gui = work / "gui-setup";
    // Replace only the X11 event loop. Drive the real Shimmy wizard and game callbacks.
    std::ofstream(work / "driver.cpp") << R"cpp(
#include <shimmy/wizard.h>
#include <cassert>
#include <fstream>
#include <filesystem>
int shimmy_run_gui(const ShimmyGameDescriptor *game) {
    ShimmyWizardState state{};
    shimmy_wizard_init(&state, game);
    std::string path;
    std::getline(std::ifstream("image"), path);
    assert(game->edition_count == 3 && game->game_icon_png_size && game->installer_icon_png_size);
    assert(game->title_banner_png_size && game->launch_game);
    if (!shimmy_wizard_set_media(&state, path.c_str())) return 1;
    assert(shimmy_wizard_go_next(&state));
    assert(shimmy_wizard_go_next(&state));
    if (std::filesystem::exists("upgrade"))
        assert(state.version_summary.relation == SHIMMY_VER_UPGRADE);
    else assert(state.version_summary.relation == SHIMMY_VER_FRESH);
    std::ofstream log("progress");
    bool ok = shimmy_wizard_execute_install(&state, [](int percent, const char *text, void *data) {
        *static_cast<std::ofstream *>(data) << text << ' ' << percent << '\n';
    }, &log);
    assert(state.step == SHIMMY_STEP_FINISH);
    shimmy_wizard_destroy(&state);
    return ok ? 0 : 1;
}
)cpp";
    auto gui_build = df::run_process(
        {"g++", "-std=c++20", version_define, "-DDF_GUI_INSTALLER", "-Wl,-z,noexecstack",
         (work / "payload.o").string(), (work / "title_art.o").string(), (work / "uninstall.o").string(),
         "-Wall", "-Wextra", "-Werror",
         "-Icode", "-I", work.string(), "packaging/linux/setup.cpp", "packaging/linux/runtime.cpp",
         "packaging/native/install.cpp", hash_o.string(), lzma, puff,
         "-I", DF_SHIMMY_DIR "/include", (work / "driver.cpp").string(), (work / "installer.o").string(),
         (work / "game.o").string(), DF_SHIMMY_LIB, "-ldl", "-pthread", "-o", gui.string()}, root);
    if (gui_build.exit_code) std::cerr << gui_build.stderr_data;
    assert(gui_build.exit_code == 0);

    // Exercise the Windows payload writer on the host with the same binary symbols as COFF.
    auto windows = work / "windows-setup";
    std::string payload("MZ\0runtime", 10);
    if (argc == 3) {
        auto packages = df::release_names("v0.0.0");
        fs::path dist = fs::absolute(argv[2]);
        auto pe = dist / packages.at("windows");
        auto run_bundle = dist / packages.at("linux");
        auto apk = dist / packages.at("android");
        fs::permissions(run_bundle, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add);
        assert(df::run_process({run_bundle.string(), "--check"}, work).exit_code == 0);
        auto run_dir = work / "run-extracted";
        assert(df::run_process({run_bundle.string(), "--extract", run_dir.string()}, work).exit_code == 0);
        auto setup_elf = run_dir / "installer/dutyfree2000-setup";
        auto x11_plugin = run_dir / "installer/shimmy_backend_x11.so";
        auto linux_game = run_dir / "game/dutyfree2000";
        assert(fs::is_regular_file(setup_elf) && fs::is_regular_file(x11_plugin) && fs::is_regular_file(linux_game));
        auto setup_dyn = df::run_process({"readelf", "-d", setup_elf.string()}, work);
        assert(setup_dyn.exit_code == 0 && setup_dyn.stdout_data.find("libX11") == std::string::npos);
        assert(setup_dyn.stdout_data.find("libwayland-client") != std::string::npos);
        auto plugin_dyn = df::run_process({"readelf", "-d", x11_plugin.string()}, work);
        assert(plugin_dyn.exit_code == 0 && plugin_dyn.stdout_data.find("libX11") != std::string::npos);
        assert(df::run_process({"x86_64-w64-mingw32-objcopy", "-O", "binary", "-j", ".payload",
                                pe.string(), "game.exe"}, work).exit_code == 0);
        assert(df::run_process({"x86_64-w64-mingw32-objcopy", "-O", "binary", "-j", ".uninst",
                                pe.string(), "Uninstall.exe"}, work).exit_code == 0);
        assert(read_str(pe).find("requireAdministrator") == std::string::npos);
        auto embedded = read_str(work / "Uninstall.exe");
        assert(embedded.starts_with("MZ") && embedded.find("asInvoker") != std::string::npos);
        payload = read_str(work / "game.exe");
        assert(payload.starts_with("MZ") && payload != read_str(pe));
        auto imports = df::run_process({"x86_64-w64-mingw32-objdump", "-p", "game.exe"}, work);
        assert(imports.exit_code == 0 && imports.stdout_data.find("StretchDIBits") != std::string::npos);
        for (auto library : {"libwinpthread", "libstdc++", "libgcc", "SDL2"})
            assert(imports.stdout_data.find(library) == std::string::npos);

        assert(df::run_process({"unzip", "-j", apk.string(), "assets/game-template.apk",
                                "lib/arm64-v8a/libdfinstaller.so"}, work).exit_code == 0);
        assert(df::run_process({"unzip", "-j", "game-template.apk", "lib/arm64-v8a/libdutyfree2000.so"}, work).exit_code == 0);

        auto win_zip = dist / packages.at("windows-portable");
        auto lin_tgz = dist / packages.at("linux-portable");
        auto win_port = work / "portable-win";
        auto lin_port = work / "portable-linux";
        fs::create_directories(win_port);
        fs::create_directories(lin_port);
        auto single_dir = [](const fs::path &parent) {
            fs::path found;
            for (const auto &entry : fs::directory_iterator(parent)) {
                assert(entry.is_directory() && found.empty());
                found = entry.path();
            }
            assert(!found.empty());
            return found;
        };
        assert(df::run_process({"unzip", "-q", win_zip.string(), "-d", win_port.string()}, work).exit_code == 0);
        auto win_root_dir = single_dir(win_port);
        assert(win_root_dir.filename().string().ends_with("-windows-x86_64"));
        assert(read_str(win_root_dir / "dutyfree2000.exe") == payload);
        for (auto f : {"portable.txt", "README.txt", "LICENSE", "version.txt"})
            assert(fs::is_regular_file(win_root_dir / f));
        assert(df::run_process({"tar", "-xzf", lin_tgz.string(), "-C", lin_port.string()}, work).exit_code == 0);
        auto lin_root_dir = single_dir(lin_port);
        assert(lin_root_dir.filename().string().ends_with("-linux-x86_64"));
        assert(fs::is_regular_file(lin_root_dir / "dutyfree2000"));
        assert((fs::status(lin_root_dir / "dutyfree2000").permissions() & fs::perms::owner_exec) != fs::perms::none);
        for (auto f : {"portable.txt", "README.txt", "LICENSE", "version.txt"})
            assert(fs::is_regular_file(lin_root_dir / f));
    }
    auto run = [&](const std::vector<std::string> &command) {
        auto result = df::run_process(command, work);
        if (result.exit_code) std::cerr << result.stderr_data << result.stdout_data;
        assert(result.exit_code == 0);
        return result.stdout_data;
    };
    if (argc == 3 || javac.exit_code == 0) {
        auto android = root / "packaging/android";
        auto helpers = fs::path(DF_SHIMMY_DIR) / "android/java/io/shimmy/installer";
        run({"javac", "--release", "11", "-sourcepath", (fs::path(DF_SHIMMY_DIR) / "android/java").string(),
             (helpers / "ShimmyNativeExtractor.java").string(), (helpers / "ShimmyAndroidConfig.java").string(),
             (android / "test/Assemble.java").string(), "-d", ".", (helpers / "ShimmyApkZipBuilder.java").string(),
             (helpers / "ShimmyLocalSigningKey.java").string(), (helpers / "ShimmyApkV2Signer.java").string(),
             (helpers / "ShimmyCrashReport.java").string(), (helpers / "ShimmyCrashStore.java").string(),
             (helpers / "ShimmyUninstallPlan.java").string(), (android / "test/GameApkTest.java").string()});
        if (argc == 3) run({"java", "-ea", "org.dutyfree2000.installer.GameApkTest", "game-template.apk"});
        else run({"java", "-ea", "org.dutyfree2000.installer.GameApkTest"});
    }
    if (argc == 3) {
        assert(std::getenv("ANDROID_HOME"));
        auto tools = fs::path(std::getenv("ANDROID_HOME")) / "build-tools/35.0.0";
        run({(tools / "zipalign").string(), "-c", "-P", "16", "4", "game.apk"});
        auto verification = run({(tools / "apksigner").string(), "verify", "--verbose", "game.apk"});
        assert(verification.find("Verified using v2 scheme (APK Signature Scheme v2): true") != std::string::npos);
        auto symbols = df::run_process({"nm", "-DC", "libdutyfree2000.so"}, work);
        assert(symbols.exit_code == 0);
        for (auto symbol : {" T ANativeActivity_onCreate", " T android_boot(", " T standalone_bind(",
                            " T r5900_interpret(", " T dfs::sys::native_frame("})
            assert(symbols.stdout_data.find(symbol) != std::string::npos);
    }
    std::ofstream(work / "dutyfree2000.exe", std::ios::binary) << payload;
    assert(df::run_process({"objcopy", "-I", "binary", "-O", "elf64-x86-64", "-B", "i386:x86-64",
                            "dutyfree2000.exe", "windows.o"}, work).exit_code == 0);
    // Run the real shortcut selection logic in the host payload test without touching a profile.
    auto driver = work / "windows.cpp";
    std::ofstream(driver) << R"cpp(
#include <cassert>
#include "install.h"
#include "shortcuts.h"
#include <vector>
using namespace installer;
int main(int argc, char **argv) {
    ShortcutOptions defaults;
    assert(defaults.start_menu && defaults.desktop);
    for (bool start : {false, true}) {
        for (bool desktop : {false, true}) {
            std::vector<fs::path> links;
            ShortcutOptions{start, desktop}.each([&](bool menu, const fs::path &relative) {
                links.push_back((menu ? "Programs" : "Desktop") / relative);
            });
            std::vector<fs::path> expected;
            if (start) expected.emplace_back("Programs/DutyFree2000/DutyFree2000.lnk");
            if (desktop) expected.emplace_back("Desktop/DutyFree2000.lnk");
            assert(links == expected);
        }
    }
    assert(argc == 3);
    install(argv[1], argv[2]);
}
)cpp";
    auto win_build = df::run_process(
        {"g++", "-std=c++20", version_define, "-Wl,-z,noexecstack", (work / "windows.o").string(),
         "-Wall", "-Wextra", "-Werror", "-Icode", "-I", work.string(),
         "-Ipackaging/native", "-Ipackaging/windows", driver.string(),
         "packaging/native/install.cpp", "packaging/windows/runtime.cpp", hash_o.string(), lzma, puff, "-o", windows.string()}, root);
    if (win_build.exit_code) std::cerr << win_build.stderr_data;
    assert(win_build.exit_code == 0);

    for (int mode = 0; mode < static_cast<int>(synthetic.size()); ++mode) {
        const auto &v = synthetic[mode];
        fs::path src = work / "my disc.bin";
        auto img = make_disc_image(v.disc_id, v.id, mode);
        std::ofstream(src, std::ios::binary).write(reinterpret_cast<const char *>(img.data()), static_cast<std::streamsize>(img.size()));
        auto win_root = work / "windows files";
        assert(df::run_process({windows.string(), src.string(), win_root.string()}).exit_code == 0);
        assert(read_str(win_root / v.id / "dutyfree2000.exe") == payload);
        assert(read_str(win_root / v.id / "version.txt") == "0.1.0-beta.2\n");
        assert(!fs::exists(win_root / "dutyfree2000.exe"));
        fs::path dest_root = work / "local files";
        auto r = df::run_process({prog.string(), src.string(), dest_root.string()});
        assert(r.exit_code == 0 && r.stdout_data == v.id + "\n");
        fs::path dest = dest_root / v.id;
        assert(read_str(dest / v.disc_id) == v.id);
        assert(read_str(dest / "dutyfree2000") == "synthetic runtime");
        assert(read_str(dest / "version.txt") == "0.1.0-beta.2\n");
        assert((fs::status(dest / "dutyfree2000").permissions() & fs::perms::owner_exec) != fs::perms::none);
        auto desktop = read_str(dest / "DutyFree2000.desktop");
        assert(desktop.find("Icon=") == std::string::npos);
        auto gui_root = work / "gui files";
        assert(df::run_process({gui.string(), src.string(), gui_root.string()}).exit_code == 0);
        auto icon = gui_root / "dutyfree2000.png";
        assert(read_str(icon) == read_str(work / "game.png"));
        assert(read_str(gui_root / v.id / "DutyFree2000.desktop").find("\nIcon=" + icon.string() + "\n") !=
               std::string::npos);
        assert(read_str(gui_root / v.id / "dutyfree2000") == "synthetic runtime");
        assert(desktop.find("Exec=\"" + (dest / "dutyfree2000").string() + "\"") != std::string::npos);
        assert(nlohmann::json::parse(read_str(dest / "version.json")).at("version") == v.id);
        assert(read_str(dest / "disc.bin") == read_str(src));
        assert(read_str(dest / "PAK/asset-MISC.PAK") == std::string(2048, 'a') + "bc");
        assert(df::run_process({prog.string(), src.string(), dest_root.string()}).exit_code != 0);
        assert(!fs::exists(dest_root / ".extracting"));
    }

    auto installed = work / "gui files";
    auto remover = installed / "uninstall-dutyfree2000";
    assert(read_str(remover) == read_str(uninstall));
    auto settings = work / "data/TimeSplitters/Recomp/settings.json";
    fs::create_directories(settings.parent_path());
    std::ofstream(settings) << "settings";
    assert(setenv("XDG_DATA_HOME", (work / "data").c_str(), 1) == 0);
    auto edition = installed / synthetic.back().id;
    fs::create_directory(edition / "memcards");
    std::ofstream(edition / "memcards/mc0.ps2") << "save";
    std::ofstream(edition / "options.cfg") << "options";
    assert(df::run_process({remover.string(), "--unknown"}).exit_code == 2);
    assert(df::run_process({remover.string(), "--yes"}).exit_code == 0);
    assert(!fs::exists(remover) && !fs::exists(installed / "dutyfree2000.png"));
    for (const auto &v : synthetic) {
        if (v.id != synthetic.back().id) assert(!fs::exists(installed / v.id));
        for (auto file : {"dutyfree2000", "disc.bin", "PAK", "DutyFree2000.desktop", "version.json", "version.txt"})
            assert(!fs::exists(installed / v.id / file));
        assert(!fs::exists(installed / v.id / v.disc_id));
    }
    assert(read_str(settings) == "settings" && read_str(edition / "options.cfg") == "options");
    assert(read_str(edition / "memcards/mc0.ps2") == "save");
    assert(df::run_process({gui.string(), (work / "my disc.bin").string(), installed.string()}).exit_code == 0);
    assert(read_str(edition / "memcards/mc0.ps2") == "save");
    assert(df::run_process({remover.string(), "--yes", "--purge-saves"}).exit_code == 0);
    assert(!fs::exists(installed) && !fs::exists(settings));
    assert(fs::exists(work / "my disc.bin"));

    auto dialog = work / "dialog";
    fs::create_directory(dialog);
    const std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
    assert(setenv("HOME", dialog.c_str(), 1) == 0);

    auto run_wizard = [&](const fs::path &image) {
        std::ofstream(dialog / "image") << image.string();
        return df::run_process({gui.string()}, dialog);
    };
    auto target_gui = work / "data/dutyfree2000";
    auto version_gui = target_gui / synthetic.back().id;
    auto link = "DutyFree2000-" + synthetic.back().id + ".desktop";
    auto menu_link = work / "data/applications" / link;
    auto desktop_link = dialog / "Desktop" / link;
    assert(run_wizard(work / "my disc.bin").exit_code == 0);

    assert(read_str(dialog / "progress").find("Copying disc image") != std::string::npos);
    assert(fs::read_symlink(menu_link) == version_gui / "DutyFree2000.desktop");
    assert(fs::read_symlink(desktop_link) == fs::read_symlink(menu_link));
    std::ofstream(dialog / "upgrade") << "yes";
    std::ofstream(version_gui / "version.txt") << "0.1.0-beta.1";
    std::ofstream(version_gui / "options.cfg") << "options";
    for (auto dir : {"mods", "memcards", "settings"}) {
        fs::create_directories(version_gui / dir);
        std::ofstream(version_gui / dir / "keep") << "user";
    }
    auto test_chd = work / "wizard.chd";
    auto &last = synthetic.back();
    auto compressed = fixture::image(make_disc_image(last.disc_id, last.id, 2), fixture::Format::V4Raw, work);
    std::ofstream(test_chd, std::ios::binary).write(reinterpret_cast<const char *>(compressed.data()), compressed.size());
    assert(run_wizard(test_chd).exit_code == 0);

    assert(read_str(version_gui / "options.cfg") == "options");
    for (auto dir : {"mods", "memcards", "settings"})
        assert(read_str(version_gui / dir / "keep") == "user");
    auto progress = read_str(dialog / "progress");
    for (auto stage : {"Extracting CHD", "Extracting game files", "Installing standalone game binary",
                       "Registering shortcuts", "100\n"})
        assert(progress.find(stage) != std::string::npos);
    assert(df::run_process({(target_gui / "uninstall-dutyfree2000").string(), "--yes"}).exit_code == 0);
    assert(!fs::is_symlink(menu_link) && !fs::is_symlink(desktop_link));
    std::ofstream(test_chd) << "invalid disc data";
    assert(run_wizard(test_chd).exit_code == 1);

    assert(setenv("HOME", home.c_str(), 1) == 0);

    using fixture::Format;
    auto chd = work / "my disc.chd";
    auto install = [&](const fixture::Bytes &bytes, const fs::path &target) {
        std::ofstream(chd, std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        return df::run_process({prog.string(), chd.string(), target.string()});
    };
    for (auto format : {Format::V4Raw, Format::V4Zlib, Format::V5Raw, Format::Cdzl, Format::Cdlz}) {
        auto target = work / std::to_string(static_cast<int>(format));
        for (const auto &v : synthetic) {
            auto bytes = fixture::image(make_disc_image(v.disc_id, v.id, v.id == "eu" ? 2 : 1), format, work);
            auto result = install(bytes, target);
            if (result.exit_code) std::cerr << result.stderr_data;
            assert(result.exit_code == 0 && result.stdout_data == v.id + "\n");
            auto dir = target / v.id;
            auto iso = make_disc_image(v.disc_id, v.id, 0);
            assert(read_str(dir / "disc.bin") == std::string(reinterpret_cast<const char *>(iso.data()), iso.size()));
            assert(read_str(dir / v.disc_id) == v.id);
            assert(read_str(dir / "PAK/asset-MISC.PAK") == std::string(2048, 'a') + "bc");
        }
    }
    auto reject = work / "reject-chd";
    const auto &v = synthetic.front();
    auto wrong = v.id;
    wrong[0] ^= 1;
    auto bad = fixture::image(make_disc_image(v.disc_id, wrong, 1), Format::Cdlz, work);
    auto mismatch = install(bad, reject);
    assert(mismatch.exit_code == 1 && mismatch.stderr_data.find("Unsupported program") != std::string::npos);
    assert(fs::is_empty(reject));
    bad = fixture::image(make_disc_image(v.disc_id, v.id, 1), Format::Cdzl, work);
    bad.pop_back();
    assert(install(bad, reject).exit_code == 1 && fs::is_empty(reject));

    fs::path bad_src = work / "bad.iso";
    fs::path reject_root = work / "reject";
    std::vector<std::vector<uint8_t>> bad_images = {
        {},
        make_disc_image("SLUS_200.90", "us-2.1", 0),
        [&]() { auto d = make_disc_image("SLES_500.78", "eu", 0); d.resize(d.size() - 2048); return d; }(),
        make_disc_image("SLES_500.78", "eu", 0, "../MISC.PAK"),
    };
    for (const auto &d : bad_images) {
        std::ofstream(bad_src, std::ios::binary).write(reinterpret_cast<const char *>(d.data()), static_cast<std::streamsize>(d.size()));
        assert(df::run_process({prog.string(), bad_src.string(), reject_root.string()}).exit_code == 1);
        assert(fs::is_empty(reject_root));
    }

    fs::remove_all(tmp);
    return 0;
}
