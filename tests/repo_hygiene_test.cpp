// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <string_view>

namespace {

bool forbidden(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    for (std::string_view suffix : {".py", ".pyw", ".pyc", ".pyo", ".pyz", ".pyi", ".ipynb",
                                    ".sh", ".bash", ".zsh", ".fish", ".bat", ".cmd", ".ps1",
                                    ".psm1", ".nsi", ".nsh", ".pl", ".rb", ".js", ".mjs", ".cjs"}) {
        if (path.ends_with(suffix)) return true;
    }
    // Android activities, APK assembly and their tests are compiled by javac.
    return path.ends_with(".java") && !path.starts_with("packaging/android/");
}

bool check(const std::string &path) {
    if (forbidden(path)) {
        std::cerr << path << ": remove tracked script\n";
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << path << ": cannot open tracked file\n";
        return false;
    }
    if (file.get() == '#' && file.get() == '!') {
        std::cerr << path << ": remove executable script\n";
        return false;
    }
    if (path.starts_with(".github/workflows/")) {
        file.seekg(0);
        static const std::regex interpreter(R"(\bpython([0-9]+(\.[0-9]+)*)?\b)", std::regex::icase);
        std::string line;
        for (int n = 1; std::getline(file, line); ++n) {
            if (std::regex_search(line, interpreter)) {
                std::cerr << path << ':' << n << ": remove Python from workflow\n";
                return false;
            }
        }
    }
    if (file.bad()) {
        std::cerr << path << ": read failed\n";
        return false;
    }
    return true;
}

} // namespace

int main() {
    // Use the index so ignored build trees cannot affect the verdict.
    auto *files = popen("git ls-files -z", "r");
    if (!files) {
        std::cerr << "Cannot start git ls-files\n";
        return 1;
    }
    bool clean = true;
    size_t count = 0;
    std::string path;
    for (int c; (c = std::fgetc(files)) != EOF;) {
        if (c != 0) {
            path += static_cast<char>(c);
            continue;
        }
        if (!check(path)) clean = false;
        ++count;
        path.clear();
    }
    bool failed = std::ferror(files);
    if (pclose(files) != 0 || failed || !path.empty() || !count) {
        std::cerr << "Cannot enumerate tracked files from the repository root\n";
        return 1;
    }
    std::cout << "Checked " << count << " tracked files\n";
    return clean ? 0 : 1;
}
