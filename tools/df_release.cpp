// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_release.h"
#include "df_versions.h"
#include "host.h"
#include <algorithm>
#include <cctype>
#include <regex>
#include <shimmy/release.h>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr std::string_view kNightlyTag = "nightly";
constexpr std::string_view kNightlyPrefix = "nightly-";
constexpr const char *kNightlyFileVersion = "0.0.0-nightly";
constexpr size_t kDateDigits = 8;
constexpr size_t kYearDigits = 4;
constexpr size_t kMonthDigits = 2;
constexpr size_t kDayOffset = 6;
constexpr int kMonthsPerYear = 12;
constexpr int kFebruary = 2;
constexpr int kFebruaryLeapDays = 29;
constexpr int kLeapYearCycle = 4;
constexpr int kCenturyCycle = 100;
constexpr int kLeapCenturyCycle = 400;
constexpr int kDaysInMonth[kMonthsPerYear] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

constexpr size_t kChangelogScopeGroup = 2;
constexpr size_t kChangelogDescGroup = 3;
constexpr std::string_view kSkippedScopes[] = {"ci", "test", "docs", "chore"};
constexpr const char *kInitialChangelog = "- Initial release";

// Nothing in the scan section is a link: the badges are plain images and the names are plain code.
constexpr const char *kTopBadge = "![Virus Scan: Clean]"
                                  "(https://img.shields.io/badge/Virus_Scan-All_Files_Clean-2ea44f"
                                  "?style=for-the-badge)";
constexpr const char *kRowBadge = "https://img.shields.io/badge/Clean-0_threats-2ea44f";
constexpr const char *kPlatformKeys[] = {
    "windows", "windows-portable", "windows-x86", "windows-x86-portable",
    "linux",   "linux-portable",   "android"};

/** True when every character of the text is a decimal digit. */
bool all_digits(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

/** True when the Gregorian calendar gives the year a leap day. */
bool is_leap_year(int year) {
    const bool fourth_year = year % kLeapYearCycle == 0 && year % kCenturyCycle != 0;
    return fourth_year || (year % kLeapCenturyCycle == 0);
}

/** The days of a month of a year, counting the leap day. */
int days_in_month(int year, int month) {
    if (month == kFebruary && is_leap_year(year)) {
        return kFebruaryLeapDays;
    }
    return kDaysInMonth[month - 1];
}

/** True when the text is a real calendar date written as eight digits. */
bool valid_yyyymmdd(std::string_view s) {
    if (s.size() != kDateDigits || !all_digits(s)) {
        return false;
    }
    int year = std::stoi(std::string(s.substr(0, kYearDigits)));
    int month = std::stoi(std::string(s.substr(kYearDigits, kMonthDigits)));
    int day = std::stoi(std::string(s.substr(kDayOffset, kMonthDigits)));
    if (month < 1 || month > kMonthsPerYear || day < 1) {
        return false;
    }
    return day <= days_in_month(year, month);
}

/** Runs a tool for real and returns what it printed. */
ProcessResult default_runner(const std::vector<std::string> &cmd, const fs::path &cwd) {
    return collect_output(cmd, cwd, false);
}

/** The lines of a receipt: the hash and name of each release file with a status word. */
std::string receipt_lines(const fs::path &root, std::string_view tag, const char *status) {
    std::ostringstream out;
    for (const auto &p : release_assets(root, tag)) {
        out << sha256_file(p) << "  " << p.filename().string() << "  " << status << "\n";
    }
    return out.str();
}

/** Every release file as a Shimmy scan entry. The names and hashes outlive the entries. */
struct ReleaseFiles {
    std::vector<std::string> names, hashes;
    std::vector<ShimmyScanFile> files;
    /** Hashes every release file of the tag under the root. */
    ReleaseFiles(const fs::path &root, std::string_view tag) {
        auto paths = release_assets(root, tag);
        names.reserve(paths.size());
        hashes.reserve(paths.size());
        for (const auto &p : paths) {
            names.push_back(p.filename().string());
            hashes.push_back(sha256_file(p));
        }
        for (size_t i = 0; i < paths.size(); ++i) {
            files.push_back({names[i].c_str(), hashes[i].c_str()});
        }
    }
};

/** The version a file name carries. Nightly tags get a zero base, as Shimmy needs a digit. */
std::string file_version(std::string_view tag) {
    std::string ver = release_version(tag);
    if (ver == kNightlyTag) {
        return kNightlyFileVersion;
    }
    if (ver.starts_with(kNightlyPrefix)) {
        return std::string(kNightlyFileVersion) + "." + ver.substr(kNightlyPrefix.size());
    }
    return ver;
}

/**
 * One file name from Shimmy's naming module, written with the platform, architecture and kind in
 * lower case. The result is read back through Shimmy's parser, so a name the module would refuse
 * never ships.
 */
std::string shimmy_file_name(std::string_view ver, ShimmyReleasePlatform platform,
                             ShimmyReleaseArch arch, ShimmyReleaseKind kind, ShimmyReleaseExt ext) {
    const std::string version(ver);
    ShimmyReleaseError error = SHIMMY_REL_OK;
    size_t need = shimmy_release_make(kProductName, version.c_str(), platform, arch, kind, ext,
                                      nullptr, 0, &error);
    if (need == 0) {
        throw std::runtime_error(std::string("Bad release name: ") +
                                 shimmy_release_error_text(error));
    }
    std::string name(need, '\0');
    shimmy_release_make(kProductName, version.c_str(), platform, arch, kind, ext, name.data(),
                        need + 1, &error);
    const size_t prefix = std::string_view(kProductName).size() + 1 + version.size() + 1;
    for (size_t i = prefix; i < name.size(); ++i) {
        name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
    }
    ShimmyReleaseName parsed;
    bool refused = shimmy_release_parse(name.c_str(), &parsed) != SHIMMY_REL_OK;
    refused = refused || parsed.platform != platform || parsed.arch != arch;
    if (refused || parsed.kind != kind || parsed.ext != ext) {
        throw std::runtime_error("Release name does not follow the naming rules");
    }
    return name;
}

/** Cuts the carriage returns and spaces off the end of the line. */
void trim_line_end(std::string &line) {
    const auto blank_end = [&] { return line.back() == '\r' || line.back() == ' '; };
    while (!line.empty() && blank_end()) {
        line.pop_back();
    }
}

/** True when commits of this scope stay out of the changelog. */
bool is_skipped_scope(const std::string &scope) {
    return std::find(std::begin(kSkippedScopes), std::end(kSkippedScopes), scope) !=
           std::end(kSkippedScopes);
}

/** The changelog text of one commit subject, empty when the subject is not listed. */
std::string changelog_entry(std::string line) {
    static const std::regex subject_re(R"(^(feat|fix)\(([^)\s]+)\)!?:\s*(.+)$)");
    trim_line_end(line);
    std::smatch m;
    if (!std::regex_match(line, m, subject_re) || is_skipped_scope(m[kChangelogScopeGroup])) {
        return std::string();
    }
    std::string desc = m[kChangelogDescGroup];
    const auto trailing = [&] { return desc.back() == '.' || desc.back() == ' '; };
    while (!desc.empty() && trailing()) {
        desc.pop_back();
    }
    if (desc.empty()) {
        return desc;
    }
    desc[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(desc[0])));
    return desc;
}

/** Turns each line of a changelog into one bullet and drops the blank lines. */
std::string normalize_bullets(std::string_view changelog) {
    std::string out;
    std::istringstream in{std::string(changelog)};
    std::string line;
    while (std::getline(in, line)) {
        size_t b = line.find_first_not_of(" \t\r");
        if (b == std::string::npos) {
            continue;
        }
        line.erase(0, b);
        if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0) {
            line.erase(0, 2);
        }
        trim_line_end(line);
        if (line.empty()) {
            continue;
        }
        out += "- " + line + "\n";
    }
    return out;
}

/** The scan table of the release files by platform key. Throws when Shimmy refuses a row. */
std::string scan_table_text(const std::map<std::string, std::string> &names,
                            const std::map<std::string, std::string> &hashes) {
    std::vector<ShimmyScanFile> rows;
    for (const char *key : kPlatformKeys) {
        const std::string &fn = names.at(key);
        rows.push_back({fn.c_str(), hashes.at(fn).c_str()});
    }
    ShimmyScanError error = SHIMMY_SCAN_OK;
    size_t bad = 0;
    size_t need = shimmy_scan_table(rows.data(), rows.size(), kRowBadge, nullptr, 0, &error, &bad);
    if (need == 0) {
        throw std::runtime_error(std::string("Scan table refused: ") +
                                 shimmy_scan_error_text(error));
    }
    std::string table(need, '\0');
    shimmy_scan_table(rows.data(), rows.size(), kRowBadge, table.data(), need + 1, &error, &bad);
    return table;
}

} // namespace

std::string release_version(std::string_view tag) {
    std::string t(tag);
    if (t == kNightlyTag) {
        return t;
    }
    if (t.starts_with(kNightlyPrefix)) {
        if (!valid_yyyymmdd(std::string_view(t).substr(kNightlyPrefix.size()))) {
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
    for (const auto &entry : host::list(root)) {
        actual.push_back(entry.filename().string());
    }
    std::sort(actual.begin(), actual.end());
    if (actual != expected) {
        throw std::runtime_error("Release file set differs from the installer and portable list");
    }

    std::vector<fs::path> paths;
    paths.reserve(expected.size());
    for (const auto &name : expected) {
        fs::path p = root / name;
        if (host::is_link(p) || !host::is_file(p) || host::size(p) == 0) {
            throw std::runtime_error("Missing or invalid release file");
        }
        paths.push_back(p);
    }

    auto sums = host::open_read(root / "SHA256SUMS");
    const std::string have((std::istreambuf_iterator<char>(*sums)),
                           std::istreambuf_iterator<char>());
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
        const bool mismatch = error == SHIMMY_YARAX_ERR_HASH || error == SHIMMY_YARAX_ERR_DIGEST;
        if (mismatch || error == SHIMMY_YARAX_ERR_STATUS || error == SHIMMY_YARAX_ERR_MISSING) {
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
        const bool mismatch = error == SHIMMY_ATTEST_ERR_HASH || error == SHIMMY_ATTEST_ERR_DIGEST;
        if (mismatch || error == SHIMMY_ATTEST_ERR_STATUS || error == SHIMMY_ATTEST_ERR_MISSING) {
            msg += " (" + rf.names[bad] + ")";
        }
        throw std::runtime_error(msg);
    }
}

std::string release_changelog(std::string_view subjects, size_t max_entries) {
    std::vector<std::string> seen;
    std::string out;
    std::istringstream in{std::string(subjects)};
    std::string line;
    while (seen.size() < max_entries && std::getline(in, line)) {
        std::string desc = changelog_entry(line);
        if (desc.empty() || std::find(seen.begin(), seen.end(), desc) != seen.end()) {
            continue;
        }
        seen.push_back(desc);
        out += "- " + desc + "\n";
    }
    return out;
}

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

    std::string trimmed_log = normalize_bullets(changelog);
    while (!trimmed_log.empty() && trimmed_log.back() == '\n') {
        trimmed_log.pop_back();
    }
    if (trimmed_log.empty()) {
        trimmed_log = kInitialChangelog;
    }
    std::ostringstream out;
    out << "### Changelog\n\n" << trimmed_log << "\n\n";
    out << kTopBadge << "\n\n";
    out << scan_table_text(names, hashes);
    out << "\nScanned using YARA-X and attested by GitHub\n";
    return out.str();
}

std::string release_scan(const fs::path &root, std::string_view tag, const fs::path &rules,
                         const ToolRunner &runner) {
    ToolRunner run = runner ? runner : default_runner;
    if (!host::is_file(rules) || host::size(rules) == 0) {
        throw std::runtime_error("Missing or empty YARA-X rules file");
    }
    auto paths = release_assets(root, tag);
    // Each file is scanned on its own so a match or an error names the file.
    for (const auto &p : paths) {
        ProcessResult r =
            run({"yr", "scan", host::canonical(rules).string(), host::canonical(p).string()}, root);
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
        ProcessResult r = run({"gh", "attestation", "verify", host::canonical(p).string(), "--repo",
                               std::string(repo)},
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
