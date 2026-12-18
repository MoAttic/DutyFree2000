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

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return text;
}

// Shell is the one scripting language the project allows, and only in the CI folder.
bool shellAllowed(const std::string &path) {
    return path.starts_with("tools/ci/") && lower(path).ends_with(".sh");
}

bool forbidden(const std::string &original) {
    if (shellAllowed(original)) return false;
    std::string path = lower(original);
    for (std::string_view suffix : {".py", ".pyw", ".pyc", ".pyo", ".pyz", ".pyi", ".ipynb",
                                    ".sh", ".bash", ".zsh", ".fish", ".bat", ".cmd", ".ps1",
                                    ".psm1", ".nsi", ".nsh", ".pl", ".rb", ".js", ".mjs", ".cjs"}) {
        if (path.ends_with(suffix)) return true;
    }
    return path.ends_with(".java");
}

// A shebang line is only accepted on an allowed shell script, and only for a POSIX shell.
bool shebangAllowed(const std::string &path, const std::string &firstLine) {
    if (!firstLine.starts_with("#!")) return true;
    if (!shellAllowed(path)) return false;
    static const std::regex shell(R"(^#!\s*(/usr/bin/env\s+)?(/usr/bin/|/bin/)?(ba)?sh(\s.*)?$)");
    return std::regex_match(firstLine, shell);
}

bool workflowLineAllowed(const std::string &line) {
    static const std::regex interpreter(R"(\bpython([0-9]+(\.[0-9]+)*)?\b)", std::regex::icase);
    return !std::regex_search(line, interpreter);
}

int selfTest() {
    struct PathCase {
        const char *path;
        bool rejected;
    };
    const PathCase paths[] = {
        {"tools/ci/ci.sh", false},
        {"tools/ci/lib/step.sh", false},
        {"tools/ci/CI.SH", false},
        {"tools/ci/run.bash", true},
        {"tools/ci/run.zsh", true},
        {"tools/ci/run.fish", true},
        {"tools/ci/run.py", true},
        {"tools/ci/Run.java", true},
        {"tools/ci/run.ps1", true},
        {"tools/ci/Run.PS1", true},
        {"tools/ci/run.sh.py", true},
        {"tools/ci/run.bat", true},
        {"tools/ci/run.cmd", true},
        {"tools/ci/run.rb", true},
        {"tools/ci/run.pl", true},
        {"tools/ci/run.js", true},
        {"tools/ci/run.nsi", true},
        {"tools/run.sh", true},
        {"tools/ci.sh", true},
        {"tools/cix/run.sh", true},
        {"code/run.sh", true},
        {"run.sh", true},
        {"packaging/build.sh", true},
        {".github/workflows/run.sh", true},
        {"packaging/build.py", true},
        {"packaging/Build.PY", true},
        {"app/Main.java", true},
        {"tools/df_tool.cpp", false},
        {"CMakeLists.txt", false},
    };
    int failures = 0;
    for (const auto &c : paths) {
        if (forbidden(c.path) != c.rejected) {
            std::cerr << "self test: " << c.path << " should be "
                      << (c.rejected ? "rejected" : "accepted") << '\n';
            ++failures;
        }
    }
    struct ShebangCase {
        const char *path;
        const char *line;
        bool ok;
    };
    const ShebangCase shebangs[] = {
        {"tools/ci/ci.sh", "#!/usr/bin/env bash", true},
        {"tools/ci/ci.sh", "#!/bin/sh", true},
        {"tools/ci/ci.sh", "#!/bin/bash -eu", true},
        {"tools/ci/ci.sh", "#!/usr/bin/env python3", false},
        {"tools/ci/ci.sh", "#!/usr/bin/perl", false},
        {"tools/ci/ci.sh", "# plain comment", true},
        {"tools/run.sh", "#!/usr/bin/env bash", false},
        {"code/tool", "#!/bin/sh", false},
        {"code/tool", "#!/usr/bin/env python3", false},
        {"code/tool.cpp", "// SPDX", true},
    };
    for (const auto &c : shebangs) {
        if (shebangAllowed(c.path, c.line) != c.ok) {
            std::cerr << "self test: shebang '" << c.line << "' in " << c.path << " should be "
                      << (c.ok ? "accepted" : "rejected") << '\n';
            ++failures;
        }
    }
    for (const char *line : {"run: python3 build.py", "uses: x # Python 3.12", "PYTHON -V"}) {
        if (workflowLineAllowed(line)) {
            std::cerr << "self test: workflow line should be rejected: " << line << '\n';
            ++failures;
        }
    }
    for (const char *line : {"run: tools/ci/ci.sh default", "name: Pythonic"}) {
        if (!workflowLineAllowed(line)) {
            std::cerr << "self test: workflow line should be accepted: " << line << '\n';
            ++failures;
        }
    }
    return failures;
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
    std::string first;
    std::getline(file, first);
    if (!first.empty() && first.back() == '\r') first.pop_back();
    if (!shebangAllowed(path, first)) {
        std::cerr << path << ": remove executable script\n";
        return false;
    }
    if (path.starts_with(".github/workflows/")) {
        file.clear();
        file.seekg(0);
        std::string line;
        for (int n = 1; std::getline(file, line); ++n) {
            if (!workflowLineAllowed(line)) {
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
    if (int failures = selfTest()) {
        std::cerr << failures << " self test case(s) failed\n";
        return 1;
    }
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
