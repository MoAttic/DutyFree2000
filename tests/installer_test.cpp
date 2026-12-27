// SPDX-License-Identifier: GPL-3.0-or-later
// The release tooling and the package files of the repository. The release folder is held in memory
// and every tool is faked, so no child process runs. The repository files are only read.
#include "df_recomp.h"
#include "df_release.h"
#include "df_versions.h"
#include "dfs_check.h"
#include "fakes/fake_host.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <shimmy/release.h>
#include <sstream>
#include <string>
#include <vector>
#ifdef DF_WRAP_PROCESS
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

const std::string kTag = "v1.2.3-rc.1";
const std::string kRepo = "MoAttic/DutyFree2000";
const fs::path kDist = "/dist";
const fs::path kRules = "/rules/core.yar";

std::string read_str(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool throws(const std::function<void()> &action) {
    try {
        action();
    } catch (const std::exception &) {
        return true;
    }
    return false;
}

std::string replaced(std::string text, const std::string &from, const std::string &to) {
    const size_t at = text.find(from);
    CHECK(at != std::string::npos);
    if (at != std::string::npos)
        text.replace(at, from.size(), to);
    return text;
}

/** Fills the fake release folder with the seven packages, their checksums and the rules. */
std::map<std::string, std::string> build_release() {
    fake_disk().clear();
    const auto names = df::release_names(kTag);
    for (const auto &[plat, name] : names)
        fake_disk().put(kDist / name, name);
    fake_disk().put(kDist / "SHA256SUMS", df::release_checksums(kDist, kTag));
    fake_disk().put(kRules, "rule never { condition: false }\n");
    return names;
}

df::ProcessResult clean_tool(const std::vector<std::string> &, const fs::path &) {
    return {0, "", ""};
}

// The quoted file names of the workflow's SHA256SUMS command, in order, with the version filled in.
std::vector<std::string> workflow_checksum_names(const std::string &workflow,
                                                 const std::string &file_ver) {
    const std::string start = "sha256sum \\\n";
    const size_t begin = workflow.find(start);
    const size_t end = workflow.find("> SHA256SUMS", begin);
    if (begin == std::string::npos || end == std::string::npos)
        return {};
    const std::string placeholder = "${file_ver}";
    std::vector<std::string> out;
    std::istringstream lines(workflow.substr(begin + start.size(), end - begin - start.size()));
    for (std::string line; std::getline(lines, line);) {
        const size_t open = line.find('"');
        const size_t close = line.rfind('"');
        if (open == std::string::npos || close <= open)
            return {};
        std::string name = line.substr(open + 1, close - open - 1);
        const size_t at = name.find(placeholder);
        if (at == std::string::npos)
            return {};
        out.push_back(name.replace(at, placeholder.size(), file_ver));
    }
    return out;
}

void package_files_carry_art_notices_and_schema(const fs::path &root) {
    const auto title = read_str(root / "assets/dutyfree2000-title.png");
    CHECK(title.starts_with("\x89PNG\r\n\x1a\n"));
    CHECK(df::sha256_hex(title.data(), title.size()) ==
          "60c143ffdddbb48741cafe4319070ef33befeb39504ae8b160317eb78bf30012");
    const auto package = read_str(root / "packaging/build.cmake");
    for (auto option : {"shimmy_android_apk", "GAME_ACTIVITY NATIVE", "DATA_DIR edition",
                        "DATA_MARKER_FILE disc.bin", "PACKAGE_ID org.dutyfree2000",
                        "EXTRACTOR_LIBRARY dfinstaller", "ICON_PNG"})
        CHECK(package.find(option) != std::string::npos);
    CHECK(read_str(root / "assets/dutyfree2000-game-icon.png").starts_with("\x89PNG\r\n\x1a\n"));
    // Every package carries the notices of the libraries inside the game, and one schema of a pack.
    const auto notices = read_str(root / "packaging/THIRD_PARTY.txt");
    for (const char *owner : {"Jorrit Rouwe", "Loup Vaillant", "Guillaume Blanc"})
        CHECK(notices.find(owner) != std::string::npos);
    for (const char *use : {"kNoticeBytes", "THIRD_PARTY.txt=", "portable/LICENSE"})
        CHECK(package.find(use) != std::string::npos);
    const auto manifest = nlohmann::json::parse(read_str(root / "packaging/install-manifest.json"));
    CHECK(manifest.at("pack_schema_version") == 1 && manifest.at("user_bucket") == "user");
}

void versions_registry_lists_the_three_editions(const fs::path &root) {
    fake_disk().put(root / "data/versions.json", read_str(root / "data/versions.json"));
    const auto versions = df::load_versions(root / "data/versions.json");
    CHECK(versions.size() == 3);
    if (versions.size() != 3)
        return;
    CHECK(versions[0].id == "us-2.0" && versions[1].id == "us-1.1" && versions[2].id == "eu");
    const std::string inc = df::generate_versions_inc(versions);
    for (const auto &v : versions) {
        CHECK(inc.find(v.sha256) != std::string::npos);
        CHECK(inc.find(v.disc_id) != std::string::npos);
    }
}

void release_names_follow_the_naming_rules(const fs::path &root) {
    auto names = df::release_names(kTag);
    CHECK(names.size() == 7);
    const std::string base = "DutyFree2000-1.2.3-rc.1-";
    CHECK(names["windows"] == base + "windows-x86_64-installer.exe");
    CHECK(names["windows-portable"] == base + "windows-x86_64-portable.zip");
    CHECK(names["windows-x86"] == base + "windows-x86-installer.exe");
    CHECK(names["windows-x86-portable"] == base + "windows-x86-portable.zip");
    CHECK(names["linux"] == base + "linux-x86_64-installer.run");
    CHECK(names["linux-portable"] == base + "linux-x86_64-portable.tar.gz");
    CHECK(names["android"] == base + "android-universal-installer.apk");
    // Every name reads back through Shimmy's parser with its own kind. No portable launcher glob
    // matches an installer and every portable name matches its own glob.
    std::vector<std::string> sorted_names;
    for (const auto &[plat, fname] : names) {
        const bool portable = plat.ends_with("-portable");
        ShimmyReleaseName parsed;
        CHECK(shimmy_release_parse(fname.c_str(), &parsed) == SHIMMY_REL_OK &&
              parsed.kind == (portable ? SHIMMY_REL_PORTABLE : SHIMMY_REL_INSTALLER));
        CHECK(shimmy_release_glob_match("*-portable.*", fname.c_str()) == portable);
        CHECK(!shimmy_release_glob_match("*-Portable.*", fname.c_str()));
        sorted_names.push_back(fname);
    }
    CHECK(shimmy_release_is_checksums("SHA256SUMS"));
    // The workflow's SHA256SUMS command lists exactly these files in the sorted order the release
    // check reads.
    std::sort(sorted_names.begin(), sorted_names.end());
    CHECK(workflow_checksum_names(read_str(root / ".github/workflows/release.yml"), "1.2.3-rc.1") ==
          sorted_names);
    // Nightly tags have no leading digit, so the file name takes a zero base version.
    CHECK(df::release_names("nightly")["linux"] ==
          "DutyFree2000-0.0.0-nightly-linux-x86_64-installer.run");
    CHECK(df::release_names("nightly-20240229")["android"] ==
          "DutyFree2000-0.0.0-nightly.20240229-android-universal-installer.apk");
}

void release_tags_are_checked() {
    CHECK(df::release_version("nightly") == "nightly");
    CHECK(df::release_version("nightly-20240229") == "nightly-20240229");
    CHECK(df::release_version("v0.1.0-unstable.1") == "0.1.0-unstable.1");
    CHECK(df::release_version("v0.1.2") == "0.1.2");
    for (const char *bad :
         {"v1.0", "v01.0.1", "1.0.0", "nightly-20230229", "v1.0.0-rc.0", "../v1.2.3"})
        CHECK(throws([&] { (void)df::release_version(bad); }));
}

void changelog_keeps_features_and_fixes() {
    const std::string log = df::release_changelog("feat(ui): add setup screen.\n"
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
    CHECK(log == "- Add setup screen\n- Stop crackle on pause\n- New renderer\n");
    CHECK(df::release_changelog("feat(a): one\nfeat(b): two\nfeat(c): three\n", 2) ==
          "- One\n- Two\n");
    CHECK(df::release_changelog("ci(x): y\n").empty());
}

void scan_runs_yara_on_every_file_and_writes_a_receipt() {
    build_release();
    std::vector<std::vector<std::string>> calls;
    const df::ToolRunner yr = [&](const std::vector<std::string> &args, const fs::path &) {
        calls.push_back(args);
        return df::ProcessResult{0, "", ""};
    };
    const std::string receipt = df::release_scan(kDist, kTag, kRules, yr);
    CHECK(calls.size() == 8);
    for (const auto &args : calls)
        CHECK(args.size() == 4 && args[0] == "yr" && args[1] == "scan" && args[2] == kRules &&
              fs::path(args[3]).parent_path() == kDist);
    CHECK(receipt.rfind("Scanner: YARA-X\nRuleset: ", 0) == 0);
    CHECK(receipt.find("  SHA256SUMS  clean\n") != std::string::npos);
    CHECK(receipt.find("\nMatches: 0\nErrors: 0\n") != std::string::npos);
    df::release_verify_yarax(kDist, kTag, receipt);

    const df::ToolRunner matching = [](const std::vector<std::string> &, const fs::path &) {
        return df::ProcessResult{0, "Win_Trojan /tmp/file\n", ""};
    };
    const df::ToolRunner failing = [](const std::vector<std::string> &, const fs::path &) {
        return df::ProcessResult{1, "", "error: cannot read\n"};
    };
    CHECK(throws([&] { (void)df::release_scan(kDist, kTag, kRules, matching); }));
    CHECK(throws([&] { (void)df::release_scan(kDist, kTag, kRules, failing); }));
    CHECK(throws([&] { (void)df::release_scan(kDist, kTag, "/rules/missing.yar", clean_tool); }));
}

void attestation_verifies_every_file_against_the_repository() {
    build_release();
    int calls = 0;
    const df::ToolRunner gh = [&](const std::vector<std::string> &args, const fs::path &) {
        ++calls;
        CHECK(args.size() == 6 && args[0] == "gh" && args[1] == "attestation" &&
              args[2] == "verify" && args[4] == "--repo" && args[5] == kRepo);
        return df::ProcessResult{0, "", ""};
    };
    const std::string attestation = df::release_attest(kDist, kTag, kRepo, "12345", gh);
    CHECK(calls == 8 && attestation.rfind("Provider: GitHub Artifact Attestations\n", 0) == 0);
    CHECK(attestation.find("  SHA256SUMS  verified\n") != std::string::npos);
    CHECK(attestation.find("\nAttestation: 12345\n") != std::string::npos);
    df::release_verify_attestation(kDist, kTag, attestation);

    const df::ToolRunner failing = [](const std::vector<std::string> &, const fs::path &) {
        return df::ProcessResult{1, "", "error: cannot read\n"};
    };
    CHECK(throws([&] { (void)df::release_attest(kDist, kTag, kRepo, "12345", failing); }));
    CHECK(throws([&] { (void)df::release_attest(kDist, kTag, kRepo, "", clean_tool); }));
    CHECK(throws([&] { (void)df::release_attest(kDist, kTag, "", "12345", clean_tool); }));
}

void receipts_are_refused_when_they_do_not_match() {
    auto names = build_release();
    const std::string receipt = df::release_scan(kDist, kTag, kRules, clean_tool);
    const std::string attestation = df::release_attest(kDist, kTag, kRepo, "12345", clean_tool);
    const auto bad_yarax = [&](const std::string &bad) {
        return throws([&] { df::release_verify_yarax(kDist, kTag, bad); });
    };
    const auto bad_attestation = [&](const std::string &bad) {
        return throws([&] { df::release_verify_attestation(kDist, kTag, bad); });
    };
    CHECK(!bad_yarax(receipt) && !bad_attestation(attestation));
    CHECK(bad_yarax(""));
    CHECK(bad_yarax(replaced(receipt, "  clean", "  match")));
    CHECK(bad_yarax(replaced(receipt, "Scanner: YARA-X", "Scanner: Unknown")));
    CHECK(bad_yarax(replaced(receipt, "SHA256SUMS", "another")));
    CHECK(bad_yarax(replaced(receipt, "  SHA256SUMS", " SHA256SUMS")));
    CHECK(bad_yarax(replaced(receipt, "Matches: 0", "Matches: 1")));
    CHECK(bad_yarax(replaced(receipt, "Errors: 0", "Errors: 1")));
    CHECK(bad_yarax(replaced(receipt, "Errors: 0\n", "")));
    CHECK(bad_yarax(replaced(receipt, "Matches: 0\n", "Matches: 0\nMatch: rule file\n")));
    CHECK(bad_yarax(attestation));
    CHECK(bad_attestation(""));
    CHECK(bad_attestation(replaced(attestation, "  verified", "  failed")));
    CHECK(bad_attestation(
        replaced(attestation, "Provider: GitHub Artifact Attestations", "Provider: Other")));
    CHECK(bad_attestation(replaced(attestation, "SHA256SUMS", "another")));
    CHECK(bad_attestation(replaced(attestation, "Attestation: 12345\n", "")));
    CHECK(bad_attestation(replaced(attestation, "Attestation: 12345", "Attestation:  ")));
    CHECK(
        bad_attestation(replaced(attestation, "\nAttestation", "\nError: not found\nAttestation")));
    CHECK(bad_attestation(receipt));
    // A notes build needs both receipts.
    CHECK(throws([&] { (void)df::release_notes(kDist, kTag, receipt, "", "- x\n"); }));
    CHECK(throws([&] { (void)df::release_notes(kDist, kTag, "", attestation, "- x\n"); }));

    fake_disk().put(kDist / "debug.zip", "extra");
    CHECK(bad_yarax(receipt) && bad_attestation(attestation));
    fake_disk().files.erase(kDist / "debug.zip");

    // The set is exactly the seven packages and SHA256SUMS. A missing 32-bit Windows file fails.
    CHECK(df::release_assets(kDist, kTag).size() == 8);
    const fs::path portable = kDist / names["windows-x86-portable"];
    fake_disk().files.erase(portable);
    CHECK(bad_yarax(receipt) && bad_attestation(attestation));
    fake_disk().put(portable, names["windows-x86-portable"]);

    fake_disk().links.insert(portable);
    CHECK(throws([&] { (void)df::release_assets(kDist, kTag); }));
    fake_disk().links.clear();
    fake_disk().put(portable, "");
    CHECK(throws([&] { (void)df::release_assets(kDist, kTag); }));
    fake_disk().put(portable, names["windows-x86-portable"]);

    // A changed package fails the old checksums, and new checksums fail the old receipts.
    fake_disk().put(kDist / names["android"], "changed");
    CHECK(bad_yarax(receipt) && bad_attestation(attestation));
    fake_disk().put(kDist / "SHA256SUMS", df::release_checksums(kDist, kTag));
    CHECK(bad_yarax(receipt) && bad_attestation(attestation));
}

void notes_hold_the_changelog_and_a_link_free_scan_table() {
    const auto names = build_release();
    const std::string receipt = df::release_scan(kDist, kTag, kRules, clean_tool);
    const std::string attestation = df::release_attest(kDist, kTag, kRepo, "12345", clean_tool);
    const std::string notes =
        df::release_notes(kDist, kTag, receipt, attestation, "- Test changelog entry\n");
    CHECK(notes.rfind("### Changelog\n", 0) == 0);
    const auto badge = notes.find("img.shields.io/badge/Virus_Scan-All_Files_Clean");
    CHECK(badge != std::string::npos && badge > notes.find("Test changelog entry"));
    CHECK(notes.find("| File | Result | SHA-256 |") != std::string::npos);
    for (const auto &[plat, fname] : names)
        CHECK(notes.find("| `" + fname +
                         "` | ![Clean](https://img.shields.io/badge/Clean-0_threats-2ea44f) | `") !=
              std::string::npos);
    // The scan section holds no link: every target belongs to an image, and no image sits inside a
    // link.
    size_t targets = 0, images = 0;
    for (size_t at = notes.find("]("); at != std::string::npos; at = notes.find("](", at + 1)) {
        ++targets;
        const size_t open = notes.rfind('[', at);
        CHECK(open != std::string::npos && open > 0 && notes[open - 1] == '!');
    }
    for (size_t at = notes.find("!["); at != std::string::npos; at = notes.find("![", at + 1))
        ++images;
    CHECK(targets == images && images == 8);
    CHECK(notes.find("\nScanned using YARA-X and attested by GitHub\n") != std::string::npos);
    for (const char *absent :
         {"| Platform |", "`SHA256SUMS`", "| Checksums |", "[![", "<a ", "href", "github.com",
          "Scanned by ", "definitions", "### What's Changed", "### Installers & Security Scan",
          "<details>", "local compilation", "```"})
        CHECK(notes.find(absent) == std::string::npos);

    CHECK(df::release_notes(kDist, kTag, receipt, attestation, "").find("- Initial release\n") !=
          std::string::npos);
    CHECK(df::release_notes(kDist, kTag, receipt, attestation,
                            "* First entry\n\n  Second entry  \r\n- Third entry\n")
              .rfind("### Changelog\n\n- First entry\n- Second entry\n- Third entry\n\n", 0) == 0);
}

#ifdef DF_WRAP_PROCESS
/** A started child that exists only here: two pipes that each offer several chunks. */
constexpr pid_t kFakeChildPid = 4242;
constexpr int kFakeOutFd = 1000;
constexpr int kFakeErrFd = 1001;
struct FakeChild {
    bool active = false;
    std::vector<std::string> out{"a", "b", "c"}, err{"1", "2", "3"};
    size_t out_at = 0, err_at = 0;
    std::string order;
    std::vector<int> closed;
} g_child;

void both_pipes_of_a_child_are_drained_together() {
    g_child = {};
    g_child.active = true;
    const auto result = df::drain_child(kFakeChildPid, kFakeOutFd, kFakeErrFd);
    g_child.active = false;
    CHECK(result.exit_code == 7);
    CHECK(result.stdout_data == "abc" && result.stderr_data == "123");
    // A child that fills one pipe blocks, so the other pipe is read before the first one ends.
    CHECK(g_child.order == "oeoeoe");
    CHECK((g_child.closed == std::vector<int>{kFakeOutFd, kFakeErrFd}));
}
#endif

} // namespace

#ifdef DF_WRAP_PROCESS
extern "C" {
pid_t __real_waitpid(pid_t, int *, int);
int __real_poll(pollfd *, nfds_t, int);
ssize_t __real_read(int, void *, size_t);
int __real_close(int);

pid_t __wrap_waitpid(pid_t pid, int *status, int options) {
    if (!g_child.active)
        return __real_waitpid(pid, status, options);
    *status = 7 << 8;
    return pid;
}
int __wrap_close(int fd) {
    if (!g_child.active)
        return __real_close(fd);
    g_child.closed.push_back(fd);
    return 0;
}
int __wrap_poll(pollfd *fds, nfds_t count, int timeout) {
    if (!g_child.active)
        return __real_poll(fds, count, timeout);
    for (nfds_t i = 0; i < count; ++i)
        fds[i].revents = POLLIN;
    return static_cast<int>(count);
}
int __wrap___poll_chk(pollfd *fds, nfds_t count, int timeout, size_t) {
    return __wrap_poll(fds, count, timeout);
}
ssize_t __wrap_read(int fd, void *buffer, size_t size) {
    if (!g_child.active)
        return __real_read(fd, buffer, size);
    const bool out = fd == kFakeOutFd;
    auto &chunks = out ? g_child.out : g_child.err;
    size_t &at = out ? g_child.out_at : g_child.err_at;
    if (at == chunks.size())
        return 0;
    g_child.order += out ? 'o' : 'e';
    std::memcpy(buffer, chunks[at].data(), chunks[at].size());
    return static_cast<ssize_t>(chunks[at++].size());
}
}
#endif

int main(int argc, char **argv) {
    test_begin();
    CHECK(argc >= 2);
    if (argc < 2)
        return test_finish();
    const fs::path root = argv[1];
    package_files_carry_art_notices_and_schema(root);
    versions_registry_lists_the_three_editions(root);
    release_names_follow_the_naming_rules(root);
    release_tags_are_checked();
    changelog_keeps_features_and_fixes();
    scan_runs_yara_on_every_file_and_writes_a_receipt();
    attestation_verifies_every_file_against_the_repository();
    receipts_are_refused_when_they_do_not_match();
    notes_hold_the_changelog_and_a_link_free_scan_table();
#ifdef DF_WRAP_PROCESS
    both_pipes_of_a_child_are_drained_together();
#endif
    return test_finish();
}
