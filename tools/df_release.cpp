// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_release.h"
#include "df_versions.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <shimmy/release.h>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace df {

namespace {

bool valid_yyyymmdd(std::string_view s) {
    if (s.size() != 8)
        return false;
    for (char c : s) {
        if (c < '0' || c > '9')
            return false;
    }
    int y = std::stoi(std::string(s.substr(0, 4)));
    int m = std::stoi(std::string(s.substr(4, 2)));
    int d = std::stoi(std::string(s.substr(6, 2)));
    if (m < 1 || m > 12 || d < 1)
        return false;
    static constexpr int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int dim = days[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0)))
        dim = 29;
    return d <= dim;
}

ProcessResult default_runner(const std::vector<std::string> &cmd, const fs::path &cwd) {
    return run_process(cmd, cwd, false);
}

// The scan and attestation receipts hold the same file lines, with another status word.
std::string receipt_lines(const fs::path &root, std::string_view tag, const char *status) {
    std::ostringstream out;
    for (const auto &p : release_assets(root, tag)) {
        out << sha256_file(p) << "  " << p.filename().string() << "  " << status << "\n";
    }
    return out.str();
}

// Checks a receipt text with Shimmy against every release file. The names and hashes outlive the
// call.
struct ReleaseFiles {
    std::vector<std::string> names, hashes;
    std::vector<ShimmyScanFile> files;
    ReleaseFiles(const fs::path &root, std::string_view tag) {
        auto paths = release_assets(root, tag);
        names.reserve(paths.size());
        hashes.reserve(paths.size());
        for (const auto &p : paths) {
            names.push_back(p.filename().string());
            hashes.push_back(sha256_file(p));
        }
        for (size_t i = 0; i < paths.size(); ++i)
            files.push_back({names[i].c_str(), hashes[i].c_str()});
    }
};

} // namespace

std::string release_version(std::string_view tag) {
    std::string t(tag);
    if (t == "nightly")
        return t;
    if (t.rfind("nightly-", 0) == 0) {
        if (!valid_yyyymmdd(std::string_view(t).substr(8))) {
            throw std::runtime_error("Invalid release tag");
        }
        return t;
    }
    static const std::regex semver_re(
        R"(^v(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}(?:-[a-z]+\.[1-9][0-9]*)?$)");
    if (!std::regex_match(t, semver_re)) {
        throw std::runtime_error("Invalid release tag");
    }
    return t.substr(1);
}

namespace {

// The version a file name carries. Shimmy needs a leading digit, so the nightly tags take a zero
// base.
std::string file_version(std::string_view tag) {
    std::string ver = release_version(tag);
    if (ver == "nightly")
        return "0.0.0-nightly";
    if (ver.rfind("nightly-", 0) == 0)
        return "0.0.0-nightly." + ver.substr(8);
    return ver;
}

// One file name from Shimmy's naming module, written with the platform, architecture and kind in
// lower case. The result is read back through Shimmy's parser, so a name the module would refuse
// never ships.
std::string shimmy_file_name(std::string_view ver, ShimmyReleasePlatform platform,
                             ShimmyReleaseArch arch, ShimmyReleaseKind kind, ShimmyReleaseExt ext) {
    const std::string version(ver);
    ShimmyReleaseError error = SHIMMY_REL_OK;
    size_t need = shimmy_release_make(kProductName, version.c_str(), platform, arch, kind, ext,
                                      nullptr, 0, &error);
    if (need == 0)
        throw std::runtime_error(std::string("Bad release name: ") +
                                 shimmy_release_error_text(error));
    std::string name(need, '\0');
    shimmy_release_make(kProductName, version.c_str(), platform, arch, kind, ext, name.data(),
                        need + 1, &error);
    const size_t prefix = std::string_view(kProductName).size() + 1 + version.size() + 1;
    for (size_t i = prefix; i < name.size(); ++i)
        name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
    ShimmyReleaseName parsed;
    if (shimmy_release_parse(name.c_str(), &parsed) != SHIMMY_REL_OK ||
        parsed.platform != platform || parsed.arch != arch || parsed.kind != kind ||
        parsed.ext != ext)
        throw std::runtime_error("Release name fails Shimmy parsing");
    return name;
}

} // namespace

std::map<std::string, std::string> release_names(std::string_view tag) {
    std::string ver = file_version(tag);
    return {
        {"windows", shimmy_file_name(ver, SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64,
                                     SHIMMY_REL_INSTALLER, SHIMMY_REL_EXE)},
        {"windows-portable", shimmy_file_name(ver, SHIMMY_REL_WINDOWS, SHIMMY_REL_X86_64,
                                              SHIMMY_REL_PORTABLE, SHIMMY_REL_ZIP)},
        {"windows-x86", shimmy_file_name(ver, SHIMMY_REL_WINDOWS, SHIMMY_REL_X86,
                                         SHIMMY_REL_INSTALLER, SHIMMY_REL_EXE)},
        {"windows-x86-portable", shimmy_file_name(ver, SHIMMY_REL_WINDOWS, SHIMMY_REL_X86,
                                                  SHIMMY_REL_PORTABLE, SHIMMY_REL_ZIP)},
        {"linux", shimmy_file_name(ver, SHIMMY_REL_LINUX, SHIMMY_REL_X86_64, SHIMMY_REL_INSTALLER,
                                   SHIMMY_REL_RUN)},
        {"linux-portable", shimmy_file_name(ver, SHIMMY_REL_LINUX, SHIMMY_REL_X86_64,
                                            SHIMMY_REL_PORTABLE, SHIMMY_REL_TAR_GZ)},
        {"android", shimmy_file_name(ver, SHIMMY_REL_ANDROID, SHIMMY_REL_UNIVERSAL,
                                     SHIMMY_REL_INSTALLER, SHIMMY_REL_APK)},
    };
}

std::string release_checksums(const fs::path &root, std::string_view tag) {
    auto n = release_names(tag);
    std::vector<std::string> sorted;
    for (const auto &[k, v] : n) {
        (void)k;
        sorted.push_back(v);
    }
    std::sort(sorted.begin(), sorted.end());
    std::ostringstream out;
    for (const auto &name : sorted) {
        out << sha256_file(root / name) << "  " << name << "\n";
    }
    return out.str();
}

std::vector<fs::path> release_assets(const fs::path &root, std::string_view tag) {
    auto n = release_names(tag);
    std::vector<std::string> expected;
    for (const auto &[k, v] : n) {
        (void)k;
        expected.push_back(v);
    }
    expected.push_back(shimmy_release_checksums_name());
    std::sort(expected.begin(), expected.end());

    std::vector<std::string> actual;
    for (const auto &ent : fs::directory_iterator(root)) {
        actual.push_back(ent.path().filename().string());
    }
    std::sort(actual.begin(), actual.end());
    if (actual != expected) {
        throw std::runtime_error("Release file set differs from the installer and portable list");
    }

    std::vector<fs::path> paths;
    paths.reserve(expected.size());
    for (const auto &name : expected) {
        fs::path p = root / name;
        if (fs::is_symlink(p) || !fs::is_regular_file(p) || fs::file_size(p) == 0) {
            throw std::runtime_error("Missing or invalid release file");
        }
        paths.push_back(p);
    }

    std::ifstream in(root / "SHA256SUMS", std::ios::binary);
    std::string have((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (have != release_checksums(root, tag)) {
        throw std::runtime_error("Release checksum mismatch");
    }
    return paths;
}

void release_verify_yarax(const fs::path &root, std::string_view tag, std::string_view receipt) {
    ReleaseFiles rf(root, tag);
    std::string text(receipt);
    size_t bad = 0;
    ShimmyYaraxError error =
        shimmy_yarax_verify(text.c_str(), rf.files.data(), rf.files.size(), &bad);
    if (error != SHIMMY_YARAX_OK) {
        std::string msg = std::string("YARA-X receipt refused: ") + shimmy_yarax_error_text(error);
        if (error == SHIMMY_YARAX_ERR_HASH || error == SHIMMY_YARAX_ERR_DIGEST ||
            error == SHIMMY_YARAX_ERR_STATUS || error == SHIMMY_YARAX_ERR_MISSING) {
            msg += " (" + rf.names[bad] + ")";
        }
        throw std::runtime_error(msg);
    }
}

void release_verify_attestation(const fs::path &root, std::string_view tag,
                                std::string_view receipt) {
    ReleaseFiles rf(root, tag);
    std::string text(receipt);
    size_t bad = 0;
    ShimmyAttestError error =
        shimmy_attestation_verify(text.c_str(), rf.files.data(), rf.files.size(), &bad);
    if (error != SHIMMY_ATTEST_OK) {
        std::string msg =
            std::string("Attestation receipt refused: ") + shimmy_attestation_error_text(error);
        if (error == SHIMMY_ATTEST_ERR_HASH || error == SHIMMY_ATTEST_ERR_DIGEST ||
            error == SHIMMY_ATTEST_ERR_STATUS || error == SHIMMY_ATTEST_ERR_MISSING) {
            msg += " (" + rf.names[bad] + ")";
        }
        throw std::runtime_error(msg);
    }
}

std::string release_changelog(std::string_view subjects, size_t max_entries) {
    static const std::regex subject_re(R"(^(feat|fix)\(([^)\s]+)\)!?:\s*(.+)$)");
    std::vector<std::string> seen;
    std::string out;
    std::istringstream in{std::string(subjects)};
    std::string line;
    while (seen.size() < max_entries && std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        std::smatch m;
        if (!std::regex_match(line, m, subject_re))
            continue;
        std::string scope = m[2];
        if (scope == "ci" || scope == "test" || scope == "docs" || scope == "chore")
            continue;
        std::string desc = m[3];
        while (!desc.empty() && (desc.back() == '.' || desc.back() == ' '))
            desc.pop_back();
        if (desc.empty())
            continue;
        desc[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(desc[0])));
        if (std::find(seen.begin(), seen.end(), desc) != seen.end())
            continue;
        seen.push_back(desc);
        out += "- " + desc + "\n";
    }
    return out;
}

namespace {

std::string normalize_bullets(std::string_view changelog) {
    std::string out;
    std::istringstream in{std::string(changelog)};
    std::string line;
    while (std::getline(in, line)) {
        size_t b = line.find_first_not_of(" \t\r");
        if (b == std::string::npos)
            continue;
        line.erase(0, b);
        if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0)
            line.erase(0, 2);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        if (line.empty())
            continue;
        out += "- " + line + "\n";
    }
    return out;
}

} // namespace

std::string release_notes(const fs::path &root, std::string_view tag,
                          std::string_view yarax_receipt, std::string_view attestation_receipt,
                          std::string_view changelog) {
    release_verify_yarax(root, tag, yarax_receipt);
    release_verify_attestation(root, tag, attestation_receipt);

    auto names = release_names(tag);
    std::map<std::string, std::string> hashes;
    for (const auto &p : release_assets(root, tag)) {
        hashes[p.filename().string()] = sha256_file(p);
    }

    // Nothing in the scan section is a link: the badges are plain images and the names are plain
    // code.
    const std::string top_badge = "![Virus Scan: "
                                  "Clean](https://img.shields.io/badge/"
                                  "Virus_Scan-All_Files_Clean-2ea44f?style=for-the-badge)";
    static constexpr const char *kRowBadge = "https://img.shields.io/badge/Clean-0_threats-2ea44f";

    std::ostringstream out;
    std::string trimmed_log = normalize_bullets(changelog);
    while (!trimmed_log.empty() && trimmed_log.back() == '\n')
        trimmed_log.pop_back();
    if (trimmed_log.empty()) {
        trimmed_log = "- Initial release";
    }
    out << "### Changelog\n\n" << trimmed_log << "\n\n";
    out << top_badge << "\n\n";

    static constexpr const char *keys[] = {
        "windows", "windows-portable", "windows-x86", "windows-x86-portable",
        "linux",   "linux-portable",   "android"};
    std::vector<ShimmyScanFile> rows;
    for (const char *key : keys) {
        const std::string &fn = names.at(key);
        rows.push_back({fn.c_str(), hashes.at(fn).c_str()});
    }
    ShimmyScanError error = SHIMMY_SCAN_OK;
    size_t bad = 0;
    size_t need = shimmy_scan_table(rows.data(), rows.size(), kRowBadge, nullptr, 0, &error, &bad);
    if (need == 0)
        throw std::runtime_error(std::string("Scan table refused: ") +
                                 shimmy_scan_error_text(error));
    std::string table(need, '\0');
    shimmy_scan_table(rows.data(), rows.size(), kRowBadge, table.data(), need + 1, &error, &bad);
    out << table;
    out << "\nScanned using YARA-X and attested by GitHub\n";
    return out.str();
}

std::string release_scan(const fs::path &root, std::string_view tag, const fs::path &rules,
                         const ToolRunner &runner) {
    ToolRunner run = runner ? runner : default_runner;
    if (!fs::is_regular_file(rules) || fs::file_size(rules) == 0) {
        throw std::runtime_error("Missing or empty YARA-X rules file");
    }
    auto paths = release_assets(root, tag);
    // Each file is scanned on its own so a match or an error names the file.
    for (const auto &p : paths) {
        ProcessResult r =
            run({"yr", "scan", fs::canonical(rules).string(), fs::canonical(p).string()}, root);
        if (r.exit_code != 0) {
            throw std::runtime_error("YARA-X scan failed for " + p.filename().string() + ": " +
                                     r.stderr_data);
        }
        if (r.stdout_data.find_first_not_of(" \t\r\n") != std::string::npos) {
            throw std::runtime_error("YARA-X rule matched " + p.filename().string() + ": " +
                                     r.stdout_data);
        }
    }
    std::string receipt = "Scanner: YARA-X\nRuleset: " + sha256_file(rules) + "\n";
    receipt += receipt_lines(root, tag, "clean");
    receipt += "Matches: 0\nErrors: 0\n";
    release_verify_yarax(root, tag, receipt);
    return receipt;
}

std::string release_attest(const fs::path &root, std::string_view tag, std::string_view repo,
                           std::string_view attestation_id, const ToolRunner &runner) {
    ToolRunner run = runner ? runner : default_runner;
    if (repo.empty() || attestation_id.empty()) {
        throw std::runtime_error("Missing repository or attestation id");
    }
    auto paths = release_assets(root, tag);
    for (const auto &p : paths) {
        ProcessResult r = run(
            {"gh", "attestation", "verify", fs::canonical(p).string(), "--repo", std::string(repo)},
            root);
        if (r.exit_code != 0) {
            throw std::runtime_error("Attestation did not verify for " + p.filename().string() +
                                     ": " + r.stderr_data);
        }
    }
    std::string receipt = std::string(SHIMMY_ATTEST_PROVIDER) + "\n";
    receipt += receipt_lines(root, tag, "verified");
    receipt += "Attestation: " + std::string(attestation_id) + "\n";
    release_verify_attestation(root, tag, receipt);
    return receipt;
}

} // namespace df
