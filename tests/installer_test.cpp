// SPDX-License-Identifier: GPL-3.0-or-later
#include "../packaging/native/installer_version.h"
#include "chd_fixture.h"
#include "df_recomp.h"
#include "df_release.h"
#include "df_versions.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <nlohmann/json.hpp>
#include <shimmy/release.h>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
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
        for (const auto &b : blocks)
            out.insert(out.end(), b.begin(), b.end());
    }
    return out;
}

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The quoted file names of the workflow's SHA256SUMS command, in order, with the version filled in.
std::vector<std::string> workflow_checksum_names(const std::string &workflow,
                                                 const std::string &file_ver) {
    const std::string start = "sha256sum \\\n";
    const size_t begin = workflow.find(start);
    const size_t end = workflow.find("> SHA256SUMS", begin);
    assert(begin != std::string::npos && end != std::string::npos);
    const std::string placeholder = "${file_ver}";
    std::vector<std::string> out;
    std::istringstream lines(workflow.substr(begin + start.size(), end - begin - start.size()));
    for (std::string line; std::getline(lines, line);) {
        const size_t open = line.find('"');
        const size_t close = line.rfind('"');
        assert(open != std::string::npos && close > open);
        std::string name = line.substr(open + 1, close - open - 1);
        const size_t at = name.find(placeholder);
        assert(at != std::string::npos);
        name.replace(at, placeholder.size(), file_ver);
        out.push_back(name);
    }
    return out;
}

} // namespace

int main(int argc, char **argv) {
    fs::path root = (argc > 1) ? fs::path(argv[1]) : fs::current_path();
    const std::string tag = "v1.2.3-rc.1";
    const std::vector<std::string> ordered{
        "0.1.0-1",    "0.1.0-alpha", "0.1.0-beta", "0.1.0-beta.1", "0.1.0-beta.2", "0.1.0-beta.10",
        "0.1.0-rc.1", "0.1.0",       "0.1.1",      "0.10.0",       "1.0.0"};
    for (size_t i = 0; i < ordered.size(); ++i)
        for (size_t j = 0; j < ordered.size(); ++j)
            assert(installer::compare(ordered[i], ordered[j]) == (i > j) - (i < j));
    assert(installer::compare("1.0.0+build.1", "1.0.0+build.2") == 0);
    assert(installer::compare("0.1.0-beta.01", "0.1.0") == 0);

    const auto title = read_str(root / "assets/dutyfree2000-title.png");
    assert(title.starts_with("\x89PNG\r\n\x1a\n"));
    assert(df::sha256_hex(title.data(), title.size()) ==
           "60c143ffdddbb48741cafe4319070ef33befeb39504ae8b160317eb78bf30012");

    const auto package = read_str(root / "packaging/build.cmake");
    for (auto option : {"shimmy_android_apk", "GAME_ACTIVITY NATIVE", "DATA_DIR edition",
                        "DATA_MARKER_FILE disc.bin", "PACKAGE_ID org.dutyfree2000",
                        "EXTRACTOR_LIBRARY dfinstaller", "ICON_PNG"})
        assert(package.find(option) != std::string::npos);
    assert(read_str(root / "assets/dutyfree2000-game-icon.png").starts_with("\x89PNG\r\n\x1a\n"));

    // Every package carries the notices of the libraries inside the game, and one schema of a pack.
    const auto notices = read_str(root / "packaging/THIRD_PARTY.txt");
    for (const char *owner : {"Jorrit Rouwe", "Loup Vaillant", "Guillaume Blanc"})
        assert(notices.find(owner) != std::string::npos);
    for (const char *use : {"kNoticeBytes", "THIRD_PARTY.txt=", "portable/LICENSE"})
        assert(package.find(use) != std::string::npos);
    const auto manifest = nlohmann::json::parse(read_str(root / "packaging/install-manifest.json"));
    assert(manifest.at("pack_schema_version") == 1 && manifest.at("user_bucket") == "user");

    // Metadata and tag validation.
    auto versions = df::load_versions(root / "data/versions.json");
    assert(versions.size() == 3 && versions[0].id == "us-2.0" && versions[1].id == "us-1.1" &&
           versions[2].id == "eu");
    std::string inc = df::generate_versions_inc(versions);
    for (const auto &v : versions) {
        assert(inc.find(v.sha256) != std::string::npos);
        assert(inc.find(v.disc_id) != std::string::npos);
    }

    auto names = df::release_names(tag);
    assert(names.size() == 7);
    assert(names["windows"] == "DutyFree2000-1.2.3-rc.1-windows-x86_64-installer.exe");
    assert(names["windows-portable"] == "DutyFree2000-1.2.3-rc.1-windows-x86_64-portable.zip");
    assert(names["windows-x86"] == "DutyFree2000-1.2.3-rc.1-windows-x86-installer.exe");
    assert(names["windows-x86-portable"] == "DutyFree2000-1.2.3-rc.1-windows-x86-portable.zip");
    assert(names["linux"] == "DutyFree2000-1.2.3-rc.1-linux-x86_64-installer.run");
    assert(names["linux-portable"] == "DutyFree2000-1.2.3-rc.1-linux-x86_64-portable.tar.gz");
    assert(names["android"] == "DutyFree2000-1.2.3-rc.1-android-universal-installer.apk");
    // Every name reads back through Shimmy's parser with its own kind. No portable launcher glob
    // matches an installer and every portable name matches its own glob.
    for (const auto &[plat, fname] : names) {
        const bool portable = plat.ends_with("-portable");
        ShimmyReleaseName parsed;
        assert(shimmy_release_parse(fname.c_str(), &parsed) == SHIMMY_REL_OK &&
               parsed.kind == (portable ? SHIMMY_REL_PORTABLE : SHIMMY_REL_INSTALLER));
        assert(shimmy_release_glob_match("*-portable.*", fname.c_str()) == portable);
        assert(!shimmy_release_glob_match("*-Portable.*", fname.c_str()));
    }
    assert(shimmy_release_is_checksums("SHA256SUMS"));
    // The workflow's SHA256SUMS command lists exactly these files in the sorted order the release
    // check reads.
    const std::string workflow = read_str(root / ".github/workflows/release.yml");
    std::vector<std::string> sorted_names;
    for (const auto &[plat, fname] : names) {
        (void)plat;
        sorted_names.push_back(fname);
    }
    std::sort(sorted_names.begin(), sorted_names.end());
    assert(workflow_checksum_names(workflow, "1.2.3-rc.1") == sorted_names);
    // Nightly tags have no leading digit, so the file name takes a zero base version.
    assert(df::release_names("nightly")["linux"] ==
           "DutyFree2000-0.0.0-nightly-linux-x86_64-installer.run");
    assert(df::release_names("nightly-20240229")["android"] ==
           "DutyFree2000-0.0.0-nightly.20240229-android-universal-installer.apk");

    assert(df::release_version("nightly") == "nightly");
    assert(df::release_version("nightly-20240229") == "nightly-20240229");
    assert(df::release_version("v0.1.0-unstable.1") == "0.1.0-unstable.1");
    assert(df::release_version("v0.1.2") == "0.1.2");
    for (const char *bad :
         {"v1.0", "v01.0.1", "1.0.0", "nightly-20230229", "v1.0.0-rc.0", "../v1.2.3"}) {
        bool threw = false;
        try {
            (void)df::release_version(bad);
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);
    }

    // Receipt and scanner verification.
    fs::path tmp = fs::current_path() / "df-installer-test";
    fs::remove_all(tmp);
    fs::path rel_dir = tmp / "dist";
    fs::create_directories(rel_dir);
    // The Portable archive Shimmy's script packs carries the very name df_tool expects, so a build
    // and a release agree on the file set.
    for (const char *platform : {"windows", "linux"}) {
        fs::path game = tmp / (std::string("game-") + platform);
        fs::path packed = tmp / (std::string("packed-") + platform);
        std::ofstream(game) << "clean game binary";
        auto pack = df::run_process(
            {"cmake", "-DPRODUCT=DutyFree2000", "-DTITLE=DutyFree2000", "-DVERSION=1.2.3-rc.1",
             std::string("-DPLATFORM=") + platform, "-DBINARY=" + game.string(),
             "-DLICENSE=" + (root / "LICENSE").string(),
             "-DREADME=" + (root / "packaging/PORTABLE.txt").string(), "-DNAME_CASE=lower",
             "-DOUTPUT_DIR=" + packed.string(), "-P",
             std::string(DF_SHIMMY_DIR) + "/cmake/ShimmyPortableArchive.cmake"},
            tmp);
        assert(pack.exit_code == 0);
        assert(fs::is_regular_file(packed / names.at(std::string(platform) + "-portable")));
    }
    for (const auto &[plat, fname] : names) {
        (void)plat;
        std::ofstream(rel_dir / fname) << fname;
    }
    std::ofstream(rel_dir / "SHA256SUMS") << df::release_checksums(rel_dir, tag);

    fs::path rules = tmp / "core.yar";
    std::ofstream(rules) << "rule never { condition: false }\n";
    int scans = 0;
    df::ToolRunner clean_yr = [&](const std::vector<std::string> &args, const fs::path &) {
        ++scans;
        assert(args.size() == 4 && args[0] == "yr" && args[1] == "scan" &&
               args[2] == fs::canonical(rules).string());
        return df::ProcessResult{0, "", ""};
    };
    std::string receipt = df::release_scan(rel_dir, tag, rules, clean_yr);
    assert(scans == 8 && receipt.rfind("Scanner: YARA-X\nRuleset: ", 0) == 0);
    assert(receipt.find("  SHA256SUMS  clean\n") != std::string::npos &&
           receipt.find("\nMatches: 0\nErrors: 0\n") != std::string::npos);
    df::release_verify_yarax(rel_dir, tag, receipt);

    int attests = 0;
    df::ToolRunner good_gh = [&](const std::vector<std::string> &args, const fs::path &) {
        ++attests;
        assert(args.size() == 6 && args[0] == "gh" && args[1] == "attestation" &&
               args[2] == "verify" && args[4] == "--repo" && args[5] == "MoAttic/DutyFree2000");
        return df::ProcessResult{0, "", ""};
    };
    std::string attestation =
        df::release_attest(rel_dir, tag, "MoAttic/DutyFree2000", "12345", good_gh);
    assert(attests == 8 && attestation.rfind("Provider: GitHub Artifact Attestations\n", 0) == 0);
    assert(attestation.find("  SHA256SUMS  verified\n") != std::string::npos &&
           attestation.find("\nAttestation: 12345\n") != std::string::npos);
    df::release_verify_attestation(rel_dir, tag, attestation);

    std::string notes =
        df::release_notes(rel_dir, tag, receipt, attestation, "- Test changelog entry\n");
    assert(notes.rfind("### Changelog\n", 0) == 0);
    auto badge_pos = notes.find("img.shields.io/badge/Virus_Scan-All_Files_Clean");
    assert(badge_pos != std::string::npos && badge_pos > notes.find("Test changelog entry"));
    assert(notes.find("| File | Result | SHA-256 |") != std::string::npos);
    assert(notes.find("| Platform |") == std::string::npos);
    for (const auto &[plat, fname] : names) {
        (void)plat;
        assert(
            notes.find("| `" + fname +
                       "` | ![Clean](https://img.shields.io/badge/Clean-0_threats-2ea44f) | `") !=
            std::string::npos);
    }
    assert(notes.find("`SHA256SUMS`") == std::string::npos);
    assert(notes.find("| Checksums |") == std::string::npos);
    // The scan section holds no link: every target belongs to an image, and no image sits inside a
    // link.
    size_t targets = 0, images = 0;
    for (size_t at = notes.find("]("); at != std::string::npos; at = notes.find("](", at + 1)) {
        ++targets;
        size_t open = notes.rfind('[', at);
        assert(open != std::string::npos && open > 0 && notes[open - 1] == '!');
    }
    for (size_t at = notes.find("!["); at != std::string::npos; at = notes.find("![", at + 1))
        ++images;
    assert(targets == images && images == 8);
    assert(notes.find("[![") == std::string::npos && notes.find("<a ") == std::string::npos &&
           notes.find("href") == std::string::npos);
    assert(notes.find("github.com") == std::string::npos);
    assert(notes.find("\nScanned using YARA-X and attested by GitHub\n") != std::string::npos);
    assert(notes.find("Scanned by ") == std::string::npos);
    assert(notes.find("definitions") == std::string::npos);
    assert(notes.find("### What's Changed") == std::string::npos);
    assert(notes.find("### Installers & Security Scan") == std::string::npos);
    assert(notes.find("<details>") == std::string::npos);
    assert(notes.find("local compilation") == std::string::npos);
    assert(notes.find("```") == std::string::npos);

    std::string init_notes = df::release_notes(rel_dir, tag, receipt, attestation, "");
    assert(init_notes.find("- Initial release\n") != std::string::npos);

    std::string loose_notes = df::release_notes(
        rel_dir, tag, receipt, attestation, "* First entry\n\n  Second entry  \r\n- Third entry\n");
    assert(loose_notes.rfind("### Changelog\n\n- First entry\n- Second entry\n- Third entry\n\n",
                             0) == 0);

    std::string log = df::release_changelog("feat(ui): add setup screen.\n"
                                            "fix(audio): stop crackle on pause\n"
                                            "ci(release): gate on paths\n"
                                            "feat(ci): add job\n"
                                            "fix(test): flaky case\n"
                                            "feat(docs): rewrite readme\n"
                                            "fix(chore): bump\n"
                                            "docs(readme): trim\n"
                                            "not a conventional subject\n"
                                            "fix(audio): stop crackle on pause\n"
                                            "feat(gfx)!: new renderer\n");
    assert(log == "- Add setup screen\n- Stop crackle on pause\n- New renderer\n");
    assert(df::release_changelog("feat(a): one\nfeat(b): two\nfeat(c): three\n", 2) ==
           "- One\n- Two\n");
    assert(df::release_changelog("ci(x): y\n").empty());

    auto expect_bad = [&](const std::function<void()> &fn) {
        bool threw = false;
        try {
            fn();
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);
    };
    auto expect_bad_yarax = [&](const std::string &bad) {
        expect_bad([&] { df::release_verify_yarax(rel_dir, tag, bad); });
    };
    auto expect_bad_attestation = [&](const std::string &bad) {
        expect_bad([&] { df::release_verify_attestation(rel_dir, tag, bad); });
    };
    auto replace_first = [](std::string text, const std::string &from, const std::string &to) {
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    expect_bad_yarax("");
    expect_bad_yarax(replace_first(receipt, "  clean", "  match"));
    expect_bad_yarax(replace_first(receipt, "Scanner: YARA-X", "Scanner: Unknown"));
    expect_bad_yarax(replace_first(receipt, "SHA256SUMS", "another"));
    expect_bad_yarax(replace_first(receipt, "  SHA256SUMS", " SHA256SUMS"));
    expect_bad_yarax(replace_first(receipt, "Matches: 0", "Matches: 1"));
    expect_bad_yarax(replace_first(receipt, "Errors: 0", "Errors: 1"));
    expect_bad_yarax(replace_first(receipt, "Errors: 0\n", ""));
    expect_bad_yarax(replace_first(receipt, "Matches: 0\n", "Matches: 0\nMatch: rule file\n"));
    expect_bad_yarax(attestation);
    expect_bad_attestation("");
    expect_bad_attestation(replace_first(attestation, "  verified", "  failed"));
    expect_bad_attestation(
        replace_first(attestation, "Provider: GitHub Artifact Attestations", "Provider: Other"));
    expect_bad_attestation(replace_first(attestation, "SHA256SUMS", "another"));
    expect_bad_attestation(replace_first(attestation, "Attestation: 12345\n", ""));
    expect_bad_attestation(replace_first(attestation, "Attestation: 12345", "Attestation:  "));
    expect_bad_attestation(
        replace_first(attestation, "\nAttestation", "\nError: not found\nAttestation"));
    expect_bad_attestation(receipt);
    // A notes build needs both receipts.
    expect_bad([&] { (void)df::release_notes(rel_dir, tag, receipt, "", "- x\n"); });
    expect_bad([&] { (void)df::release_notes(rel_dir, tag, "", attestation, "- x\n"); });

    std::ofstream(rel_dir / "debug.zip") << "extra";
    expect_bad_yarax(receipt);
    expect_bad_attestation(attestation);
    fs::remove(rel_dir / "debug.zip");

    // The set is exactly the seven packages and SHA256SUMS. A missing 32-bit Windows file fails.
    assert(df::release_assets(rel_dir, tag).size() == 8);
    fs::rename(rel_dir / names["windows-x86-portable"], tmp / "held.zip");
    expect_bad_yarax(receipt);
    expect_bad_attestation(attestation);
    fs::rename(tmp / "held.zip", rel_dir / names["windows-x86-portable"]);

    std::ofstream(rel_dir / names["android"]) << "changed";
    expect_bad_yarax(receipt);
    expect_bad_attestation(attestation);
    std::ofstream(rel_dir / "SHA256SUMS") << df::release_checksums(rel_dir, tag);
    expect_bad_yarax(receipt);
    expect_bad_attestation(attestation);

    // Scanner and attestation failure modes.
    df::ToolRunner matching = [&](const std::vector<std::string> &, const fs::path &) {
        return df::ProcessResult{0, "Win_Trojan /tmp/file\n", ""};
    };
    df::ToolRunner failing = [&](const std::vector<std::string> &, const fs::path &) {
        return df::ProcessResult{1, "", "error: cannot read\n"};
    };
    expect_bad([&] { (void)df::release_scan(rel_dir, tag, rules, matching); });
    expect_bad([&] { (void)df::release_scan(rel_dir, tag, rules, failing); });
    expect_bad([&] { (void)df::release_scan(rel_dir, tag, tmp / "missing.yar", clean_yr); });
    expect_bad(
        [&] { (void)df::release_attest(rel_dir, tag, "MoAttic/DutyFree2000", "12345", failing); });
    expect_bad(
        [&] { (void)df::release_attest(rel_dir, tag, "MoAttic/DutyFree2000", "", good_gh); });
    expect_bad([&] { (void)df::release_attest(rel_dir, tag, "", "12345", good_gh); });

    // Native setup binary compilation and synthetic ISO/BIN extraction test.
    fs::path work = tmp / "extract";
    fs::create_directories(work);
    const struct {
        const char *key;
    } editions[] = {{"a"}, {"b"}};
    auto detect = [&] { return installer::detect(work, editions, "dutyfree2000", "0.1.0-beta.2"); };
    assert(detect().text.empty());
    fs::create_directory(work / "a");
    std::ofstream(work / "a/dutyfree2000") << "synthetic";
    assert(detect().text == "Detected unknown version, installing v0.1.0-beta.2" &&
           detect().order == 0);
    std::ofstream(work / "a/version.txt") << "1.0.0\nextra";
    assert(detect().order == 0);
    std::ofstream(work / "a/version.txt") << "0.1.0-beta.1\r\n";
    assert(detect().text == "Detected v0.1.0-beta.1, installing v0.1.0-beta.2" &&
           detect().order > 0);
    fs::create_directory(work / "b");
    std::ofstream(work / "b/version.json") << "{}";
    std::ofstream(work / "b/version.txt") << "0.1.0-beta.2";
    assert(detect().order == 0);
    std::ofstream(work / "b/version.txt") << "0.1.0";
    assert(detect().text == "Detected v0.1.0, installing v0.1.0-beta.2" && detect().order < 0);
    auto synthetic = versions;
    for (auto &v : synthetic) {
        v.elf_size = v.id.size();
        v.sha256 = df::sha256_hex(v.id.data(), v.id.size());
        v.raw["elf_size"] = v.elf_size;
        v.raw["sha256"] = v.sha256;
    }
    std::ofstream(work / "versions.inc") << df::generate_versions_inc(synthetic);
    auto prog = work / "setup";
    auto gui = work / "gui-setup";
    auto windows = work / "windows-setup";
    std::string payload("MZ\0runtime", 10);
    if (argc == 3) {
        auto packages = df::release_names("v0.0.0");
        fs::path dist = fs::absolute(argv[2]);
        auto pe = dist / packages.at("windows");
        auto run_bundle = dist / packages.at("linux");
        auto apk = dist / packages.at("android");
        // Each Portable archive holds the game binary, portable.txt, README.txt and LICENSE.
        auto entries = [&](const std::vector<std::string> &list_cmd) {
            auto listing = df::run_process(list_cmd, work);
            assert(listing.exit_code == 0);
            std::vector<std::string> out;
            std::istringstream lines(listing.stdout_data);
            for (std::string line; std::getline(lines, line);) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                if (!line.empty())
                    out.push_back(line);
            }
            std::sort(out.begin(), out.end());
            return out;
        };
        const auto zip_path = (dist / packages.at("windows-portable")).string();
        const auto tgz_path = (dist / packages.at("linux-portable")).string();
        assert((
            entries({"unzip", "-Z1", zip_path}) ==
            std::vector<std::string>{"LICENSE", "README.txt", "dutyfree2000.exe", "portable.txt"}));
        assert((entries({"tar", "-tzf", tgz_path}) ==
                std::vector<std::string>{"LICENSE", "README.txt", "dutyfree2000", "portable.txt"}));
        auto portable_license = df::run_process({"unzip", "-p", zip_path, "LICENSE"}, work);
        assert(portable_license.exit_code == 0 &&
               portable_license.stdout_data.find("Loup Vaillant") != std::string::npos);
        fs::permissions(run_bundle,
                        fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add);
        assert(df::run_process({run_bundle.string(), "--check"}, work).exit_code == 0);
        auto run_dir = work / "run-extracted";
        assert(
            df::run_process({run_bundle.string(), "--extract", run_dir.string()}, work).exit_code ==
            0);
        auto setup_elf = run_dir / "installer/dutyfree2000-setup";
        auto linux_game = run_dir / "game/dutyfree2000";
        assert(fs::is_regular_file(setup_elf) && fs::is_regular_file(linux_game));
        assert(!fs::exists(run_dir / "installer/shimmy_backend_x11.so"));
        auto setup_dyn = df::run_process({"readelf", "-d", setup_elf.string()}, work);
        assert(setup_dyn.exit_code == 0 &&
               setup_dyn.stdout_data.find("libX11") == std::string::npos);
        assert(setup_dyn.stdout_data.find("libSDL") == std::string::npos);
        assert(setup_dyn.stdout_data.find("libwayland-client") != std::string::npos);
        // The section holds the game as a gzip stream. It is much smaller than the game it carries.
        assert(df::run_process({"x86_64-w64-mingw32-objcopy", "-O", "binary", "-j", ".payload",
                                pe.string(), "game.exe.gz"},
                               work)
                   .exit_code == 0);
        const auto packed = read_str(work / "game.exe.gz");
        assert(packed.starts_with("\x1f\x8b\x08"));
        assert(df::run_process({"gzip", "-t", "game.exe.gz"}, work).exit_code == 0);
        assert(df::run_process({"gzip", "-df", "game.exe.gz"}, work).exit_code == 0);
        payload = read_str(work / "game.exe");
        assert(packed.size() < payload.size());
        for (auto &image : {read_str(pe), payload}) {
            assert(image.find("asInvoker") != std::string::npos);
            assert(image.find("PerMonitorV2") != std::string::npos);
            assert(image.find("requireAdministrator") == std::string::npos);
        }
        assert(payload.starts_with("MZ") && payload != read_str(pe));
        auto setup_imports =
            df::run_process({"x86_64-w64-mingw32-objdump", "-p", pe.string()}, work);
        assert(setup_imports.exit_code == 0 &&
               setup_imports.stdout_data.find("SDL") == std::string::npos);
        auto imports = df::run_process({"x86_64-w64-mingw32-objdump", "-p", "game.exe"}, work);
        assert(imports.exit_code == 0 &&
               imports.stdout_data.find("DLL Name:") != std::string::npos);
        for (auto library : {"libwinpthread", "libstdc++", "libgcc", "SDL"})
            assert(imports.stdout_data.find(library) == std::string::npos);

        // One APK carries both ABIs, so phones and x86_64 hosts such as Waydroid run native code.
        const auto listing = df::run_process({"unzip", "-l", apk.string()}, work);
        assert(listing.exit_code == 0);
        for (auto entry : {"lib/arm64-v8a/libdfinstaller.so", "lib/arm64-v8a/libdutyfree2000.so",
                           "lib/x86_64/libdfinstaller.so", "lib/x86_64/libdutyfree2000.so"})
            assert(listing.stdout_data.find(entry) != std::string::npos);
        assert(
            df::run_process({"unzip", "-o", "-j", apk.string(), "lib/arm64-v8a/libdfinstaller.so",
                             "lib/arm64-v8a/libdutyfree2000.so"},
                            work)
                .exit_code == 0);
    }
    auto run = [&](const std::vector<std::string> &command) {
        auto result = df::run_process(command, work);
        if (result.exit_code)
            std::cerr << result.stderr_data << result.stdout_data;
        assert(result.exit_code == 0);
        return result.stdout_data;
    };
    if (argc == 3) {
        auto apk = fs::absolute(argv[2]) / df::release_names("v0.0.0").at("android");
        assert(std::getenv("ANDROID_HOME"));
        auto tools = fs::path(std::getenv("ANDROID_HOME")) / "build-tools/35.0.0";
        run({(tools / "zipalign").string(), "-c", "-P", "16", "4", apk.string()});
        run({(tools / "apksigner").string(), "verify", "--verbose", apk.string()});
        assert(df::run_process({"unzip", "-l", apk.string(), "assets/game-template.apk"}, work)
                   .exit_code != 0);
        auto config = run({"unzip", "-p", apk.string(), "assets/shimmy-game.properties"});
        assert(config.find("dataDir=edition") != std::string::npos);
        assert(config.find("dataMarkerFile=disc.bin") != std::string::npos);
        assert(run({"readelf", "-d", "libdfinstaller.so"}).find("libSDL") == std::string::npos);
        assert(run({"nm", "-D", "libdfinstaller.so"}).find("nativeExtractMediaSet") !=
               std::string::npos);
        auto symbols = df::run_process({"nm", "-DC", "libdutyfree2000.so"}, work);
        assert(symbols.exit_code == 0);
        for (auto symbol :
             {" T ANativeActivity_onCreate", " T android_boot(", " T standalone_bind(",
              " T r5900_interpret(", " T dfs::sys::presenter("})
            assert(symbols.stdout_data.find(symbol) != std::string::npos);
    }
    fs::create_directory(work / "payload");
    std::ofstream(work / "payload/windows", std::ios::binary) << payload;
    std::ofstream(work / "payload/linux") << "synthetic runtime";
    std::ofstream(work / "assets.inc")
        << "constexpr unsigned char kReadmeBytes[]{0}, kLicenseBytes[]{0}, "
           "kNoticeBytes[]{'n'};\n";
    // The Shimmy library carries the sanitizer of this build, so the installers link the runtime
    // too.
    std::string sanitize_link = "-DCMAKE_EXE_LINKER_FLAGS=";
#if defined(__SANITIZE_ADDRESS__)
    sanitize_link += "-fsanitize=address,undefined";
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
    sanitize_link += "-fsanitize=address,undefined";
#endif
#endif
    run({"cmake", "-S", (root / "tests/installer").string(), "-B", ".", "-G", "Ninja",
         "-DDF_SHIMMY_DIR=" DF_SHIMMY_DIR, "-DDF_SHIMMY_LIB=" DF_SHIMMY_LIB, sanitize_link});
    run({"cmake", "--build", ".", "--parallel", "1"});
    assert(setenv("SHIMMY_GAME_BIN", (work / "payload/linux").c_str(), 1) == 0);
    assert(run({gui.string(), "--version"}).find("0.1.0-beta.2") != std::string::npos);

    for (int mode = 0; mode < static_cast<int>(synthetic.size()); ++mode) {
        const auto &v = synthetic[mode];
        fs::path src = work / "my disc.bin";
        auto img = make_disc_image(v.disc_id, v.id, mode);
        std::ofstream(src, std::ios::binary)
            .write(reinterpret_cast<const char *>(img.data()),
                   static_cast<std::streamsize>(img.size()));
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
        assert((fs::status(dest / "dutyfree2000").permissions() & fs::perms::owner_exec) !=
               fs::perms::none);
        auto desktop = read_str(dest / "DutyFree2000.desktop");
        assert(desktop.find("Icon=") == std::string::npos);
        auto gui_root = work / "gui files";
        assert(df::run_process({gui.string(), src.string(), gui_root.string()}).exit_code == 0);
        auto icon = gui_root / "dutyfree2000.png";
        assert(read_str(icon) == read_str(work / "game.png"));
        assert(read_str(gui_root / "THIRD_PARTY.txt") == "n");
        assert(read_str(gui_root / v.id / "DutyFree2000.desktop")
                   .find("\nIcon=" + icon.string() + "\n") != std::string::npos);
        assert(read_str(gui_root / v.id / "dutyfree2000") == "synthetic runtime");
        assert(desktop.find("Exec=\"" + (dest / "dutyfree2000").string() + "\"") !=
               std::string::npos);
        assert(nlohmann::json::parse(read_str(dest / "version.json")).at("version") == v.id);
        assert(read_str(dest / "disc.bin") == read_str(src));
        assert(read_str(dest / "PAK/asset-MISC.PAK") == std::string(2048, 'a') + "bc");
        assert(df::run_process({prog.string(), src.string(), dest_root.string()}).exit_code != 0);
        assert(!fs::exists(dest_root / ".extracting"));
    }

    auto installed = work / "gui files";
    auto remover = installed / "uninstall-dutyfree2000";
    assert(read_str(remover) == read_str(gui));
    auto settings = work / "data/dutyfree2000/settings.json";
    fs::create_directories(settings.parent_path());
    std::ofstream(settings) << "settings";
    assert(setenv("XDG_DATA_HOME", (work / "data").c_str(), 1) == 0);
    const std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
    assert(setenv("HOME", work.c_str(), 1) == 0);
    assert(setenv("XDG_STATE_HOME", (work / "state").c_str(), 1) == 0);
    auto edition = installed / synthetic.back().id;
    fs::create_directory(edition / "memcards");
    std::ofstream(edition / "memcards/mc0.ps2") << "save";
    std::ofstream(edition / "options.cfg") << "options";
    assert(df::run_process({remover.string(), "--silent"}).exit_code == 2);
    assert(df::run_process({remover.string(), "--silent", "--keep-user-data"}).exit_code == 0);
    assert(!fs::exists(remover) && !fs::exists(installed / "dutyfree2000.png"));
    for (const auto &v : synthetic) {
        if (v.id != synthetic.back().id)
            assert(!fs::exists(installed / v.id));
        for (auto file : {"dutyfree2000", "disc.bin", "PAK", "DutyFree2000.desktop", "version.json",
                          "version.txt"})
            assert(!fs::exists(installed / v.id / file));
        assert(!fs::exists(installed / v.id / v.disc_id));
    }
    assert(read_str(settings) == "settings" && read_str(edition / "options.cfg") == "options");
    assert(read_str(edition / "memcards/mc0.ps2") == "save");
    assert(df::run_process({gui.string(), (work / "my disc.bin").string(), installed.string()})
               .exit_code == 0);
    assert(read_str(edition / "memcards/mc0.ps2") == "save");
    assert(df::run_process({remover.string(), "--silent", "--remove-everything"}).exit_code == 0);
    assert(!fs::exists(installed) && !fs::exists(settings));
    assert(fs::exists(work / "my disc.bin"));

    auto dialog = work / "dialog";
    fs::create_directory(dialog);
    fs::create_directory(dialog / "Desktop");
    assert(setenv("HOME", dialog.c_str(), 1) == 0);

    auto run_wizard = [&](const fs::path &image) {
        std::ofstream(dialog / "image") << image.string();
        return df::run_process({gui.string()}, dialog);
    };
    auto target_gui = work / "data/dutyfree2000";
    auto version_gui = target_gui;
    auto link = "dutyfree2000.desktop";
    auto menu_link = work / "data/applications" / link;
    auto desktop_link = dialog / "Desktop" / link;
    assert(run_wizard(work / "my disc.bin").exit_code == 0);

    assert(read_str(dialog / "progress").find("Copying disc image") != std::string::npos);
    assert(read_str(menu_link).find((version_gui / "dutyfree2000").string()) != std::string::npos);
    assert(read_str(desktop_link) == read_str(menu_link));
    // The wizard records the pack in install-manifest.json at pack_schema_version 1.
    auto manifest_gui = read_str(target_gui / "install-manifest.json");
    assert(manifest_gui.find("\"pack_schema_version\": 1") != std::string::npos);
    assert(fs::is_directory(target_gui / "packs" / synthetic.back().id));
    fs::create_directories(version_gui / "user");
    std::ofstream(version_gui / "user" / "profile.sav") << "profile";
    std::ofstream(dialog / "upgrade") << "yes";
    std::ofstream(version_gui / "version.txt") << "0.1.0-beta.1";
    std::ofstream(version_gui / "options.cfg") << "options";
    for (auto dir : {"mods", "memcards", "settings"}) {
        fs::create_directories(version_gui / dir);
        std::ofstream(version_gui / dir / "keep") << "user";
    }
    auto test_chd = work / "wizard.chd";
    auto &last = synthetic.back();
    auto compressed =
        fixture::image(make_disc_image(last.disc_id, last.id, 2), fixture::Format::V4Raw, work);
    std::ofstream(test_chd, std::ios::binary)
        .write(reinterpret_cast<const char *>(compressed.data()), compressed.size());
    assert(run_wizard(test_chd).exit_code == 0);

    assert(read_str(version_gui / "options.cfg") == "options");
    for (auto dir : {"mods", "memcards", "settings"})
        assert(read_str(version_gui / dir / "keep") == "user");
    assert(read_str(version_gui / "user" / "profile.sav") == "profile");
    assert(read_str(target_gui / "install-manifest.json").find("\"pack_schema_version\": 1") !=
           std::string::npos);
    auto progress = read_str(dialog / "progress");
    for (auto stage : {"Extracting CHD", "Extracting game files",
                       "Installing standalone game binary", "Registering shortcuts", "100\n"})
        assert(progress.find(stage) != std::string::npos);
    assert(df::run_process(
               {(target_gui / "uninstall-dutyfree2000").string(), "--silent", "--keep-user-data"})
               .exit_code == 0);
    assert(!fs::exists(menu_link) && !fs::exists(desktop_link));
    std::ofstream(test_chd) << "invalid disc data";
    assert(run_wizard(test_chd).exit_code == 1);

    assert(setenv("HOME", home.c_str(), 1) == 0);

    using fixture::Format;
    auto chd = work / "my disc.chd";
    auto install = [&](const fixture::Bytes &bytes, const fs::path &target) {
        std::ofstream(chd, std::ios::binary)
            .write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        return df::run_process({prog.string(), chd.string(), target.string()});
    };
    for (auto format : {Format::V4Raw, Format::V4Zlib, Format::V5Raw, Format::Cdzl, Format::Cdlz}) {
        auto target = work / std::to_string(static_cast<int>(format));
        for (const auto &v : synthetic) {
            auto bytes = fixture::image(make_disc_image(v.disc_id, v.id, v.id == "eu" ? 2 : 1),
                                        format, work);
            auto result = install(bytes, target);
            if (result.exit_code)
                std::cerr << result.stderr_data;
            assert(result.exit_code == 0 && result.stdout_data == v.id + "\n");
            auto dir = target / v.id;
            auto iso = make_disc_image(v.disc_id, v.id, 0);
            assert(read_str(dir / "disc.bin") ==
                   std::string(reinterpret_cast<const char *>(iso.data()), iso.size()));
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
    assert(mismatch.exit_code == 1 &&
           mismatch.stderr_data.find("Unsupported program") != std::string::npos);
    assert(fs::is_empty(reject));
    bad = fixture::image(make_disc_image(v.disc_id, v.id, 1), Format::Cdzl, work);
    bad.pop_back();
    assert(install(bad, reject).exit_code == 1 && fs::is_empty(reject));

    fs::path bad_src = work / "bad.iso";
    fs::path reject_root = work / "reject";
    std::vector<std::vector<uint8_t>> bad_images = {
        {},
        make_disc_image("SLUS_200.90", "us-2.1", 0),
        [&]() {
            auto d = make_disc_image("SLES_500.78", "eu", 0);
            d.resize(d.size() - 2048);
            return d;
        }(),
        make_disc_image("SLES_500.78", "eu", 0, "../MISC.PAK"),
    };
    for (const auto &d : bad_images) {
        std::ofstream(bad_src, std::ios::binary)
            .write(reinterpret_cast<const char *>(d.data()),
                   static_cast<std::streamsize>(d.size()));
        assert(df::run_process({prog.string(), bad_src.string(), reject_root.string()}).exit_code ==
               1);
        assert(fs::is_empty(reject_root));
    }

#ifndef _WIN32
    {
        // A child that fills both pipes well past the 64 KiB pipe buffer must not deadlock.
        const size_t want = 200 * 1024;
        const std::string script = "head -c " + std::to_string(want) + " /dev/zero >&2; head -c " +
                                   std::to_string(want) + " /dev/zero; exit 0";
        auto r = df::run_process({"sh", "-c", script});
        assert(r.exit_code == 0);
        assert(r.stderr_data.size() == want);
        assert(r.stdout_data.size() == want);
    }
#endif

    fs::remove_all(tmp);
    return 0;
}
