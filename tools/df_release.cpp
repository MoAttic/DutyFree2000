// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_release.h"
#include "df_versions.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace df {

namespace {

bool valid_yyyymmdd(std::string_view s) {
    if (s.size() != 8) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    int y = std::stoi(std::string(s.substr(0, 4)));
    int m = std::stoi(std::string(s.substr(4, 2)));
    int d = std::stoi(std::string(s.substr(6, 2)));
    if (m < 1 || m > 12 || d < 1) return false;
    static constexpr int days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int dim = days[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) dim = 29;
    return d <= dim;
}

ProcessResult default_clam_runner(const std::vector<std::string> &args, const fs::path &cwd) {
    std::vector<std::string> cmd = {"clamscan"};
    cmd.insert(cmd.end(), args.begin(), args.end());
    auto r = run_process(cmd, cwd, false);
    if (r.exit_code != 0) {
        throw std::runtime_error("clamscan exited with code " + std::to_string(r.exit_code));
    }
    return r;
}

} // namespace

std::string release_version(std::string_view tag) {
    std::string t(tag);
    if (t == "nightly") return t;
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

std::map<std::string, std::string> release_names(std::string_view tag) {
    std::string ver = release_version(tag);
    return {
        {"windows", std::string(kProductName) + "-" + ver + "-windows-x86_64.exe"},
        {"linux", std::string(kProductName) + "-" + ver + "-linux-x86_64.run"},
        {"android", std::string(kProductName) + "-" + ver + "-android-universal.apk"},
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
    expected.push_back("SHA256SUMS");
    std::sort(expected.begin(), expected.end());

    std::vector<std::string> actual;
    for (const auto &ent : fs::directory_iterator(root)) {
        actual.push_back(ent.path().filename().string());
    }
    std::sort(actual.begin(), actual.end());
    if (actual != expected) {
        throw std::runtime_error("Release file set differs from the installer list");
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
        throw std::runtime_error("Installer checksum mismatch");
    }
    return paths;
}

void release_verify(const fs::path &root, std::string_view tag, std::string_view receipt) {
    size_t nl = receipt.find('\n');
    if (nl == std::string_view::npos) throw std::runtime_error("Missing ClamAV version");
    std::string first(receipt.substr(0, nl));
    static const std::regex ver_re(R"(^ClamAV [0-9][^\r\n]*$)");
    if (!std::regex_match(first, ver_re)) {
        throw std::runtime_error("Missing ClamAV version");
    }
    std::string_view rest = receipt.substr(nl + 1);
    std::ostringstream expected;
    for (const auto &p : release_assets(root, tag)) {
        expected << sha256_file(p) << "  " << p.filename().string() << "  OK\n";
    }
    if (rest != expected.str()) {
        throw std::runtime_error("Scan receipt mismatch");
    }
}

std::string release_changelog(std::string_view subjects, size_t max_entries) {
    static const std::regex subject_re(R"(^(feat|fix)\(([^)\s]+)\)!?:\s*(.+)$)");
    std::vector<std::string> seen;
    std::string out;
    std::istringstream in{std::string(subjects)};
    std::string line;
    while (seen.size() < max_entries && std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        std::smatch m;
        if (!std::regex_match(line, m, subject_re)) continue;
        std::string scope = m[2];
        if (scope == "ci" || scope == "test" || scope == "docs" || scope == "chore") continue;
        std::string desc = m[3];
        while (!desc.empty() && (desc.back() == '.' || desc.back() == ' ')) desc.pop_back();
        if (desc.empty()) continue;
        desc[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(desc[0])));
        if (std::find(seen.begin(), seen.end(), desc) != seen.end()) continue;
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
        if (b == std::string::npos) continue;
        line.erase(0, b);
        if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0) line.erase(0, 2);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        out += "- " + line + "\n";
    }
    return out;
}

} // namespace

std::string release_notes(const fs::path &root,
                          std::string_view tag,
                          std::string_view receipt,
                          std::string_view repo_url,
                          std::string_view run_url,
                          std::string_view changelog) {
    release_verify(root, tag, receipt);

    auto names = release_names(tag);
    std::map<std::string, std::string> hashes;
    for (const auto &p : release_assets(root, tag)) {
        hashes[p.filename().string()] = sha256_file(p);
    }

    std::string dl_base = std::string(repo_url) + "/releases/download/" + std::string(tag) + "/";
    std::string top_badge = "[![Virus Scan: Clean](https://img.shields.io/badge/Virus_Scan-All_Files_Clean-2ea44f?style=for-the-badge)](" +
                            std::string(run_url) + ")";
    std::string row_badge = "[![Clean](https://img.shields.io/badge/Clean-0_threats-2ea44f)](" +
                            std::string(run_url) + ")";

    std::ostringstream out;
    std::string trimmed_log = normalize_bullets(changelog);
    while (!trimmed_log.empty() && trimmed_log.back() == '\n') trimmed_log.pop_back();
    if (trimmed_log.empty()) {
        trimmed_log = "- Initial release";
    }
    out << "### Changelog\n\n" << trimmed_log << "\n\n";
    out << top_badge << "\n\n";
    out << "| File | Scan | SHA-256 |\n";
    out << "| --- | --- | --- |\n";

    static constexpr const char *keys[] = {"windows", "linux", "android"};
    for (const char *key : keys) {
        const std::string &fn = names.at(key);
        out << "| [" << fn << "](" << dl_base << fn << ") | "
            << row_badge << " | `" << hashes.at(fn) << "` |\n";
    }
    out << "\nScanned using [ClamAV](https://github.com/Cisco-Talos/clamav)\n";
    return out.str();
}

std::string release_scan(const fs::path &root, std::string_view tag, const ClamRunner &runner) {
    ClamRunner clam = runner ? runner : default_clam_runner;
    auto paths = release_assets(root, tag);
    std::map<fs::path, std::string> before;
    for (const auto &p : paths) before[p] = sha256_file(p);

    std::string ver_out = clam({"--version"}, root).stdout_data;
    while (!ver_out.empty() && ver_out.back() == '\n') ver_out.pop_back();
    std::string receipt = ver_out + "\n";

    std::vector<std::string> scan_args = {
        "--no-summary", "--alert-exceeds-max=yes", "--max-filesize=512M", "--max-scansize=1024M",
    };
    std::vector<std::string> want_lines;
    for (const auto &p : paths) {
        std::string resolved = fs::canonical(p).string();
        scan_args.push_back(resolved);
        want_lines.push_back(resolved + ": OK");
    }
    std::string verdicts_out = clam(scan_args, root).stdout_data;
    std::vector<std::string> got_lines;
    std::istringstream vs(verdicts_out);
    std::string line;
    while (std::getline(vs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        got_lines.push_back(line);
    }
    std::sort(got_lines.begin(), got_lines.end());
    std::sort(want_lines.begin(), want_lines.end());
    if (got_lines != want_lines) {
        throw std::runtime_error("Unexpected ClamAV verdicts: " + verdicts_out);
    }
    for (const auto &p : paths) {
        receipt += before[p] + "  " + p.filename().string() + "  OK\n";
    }
    release_verify(root, tag, receipt);
    return receipt;
}

} // namespace df
