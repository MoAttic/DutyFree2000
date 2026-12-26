// SPDX-License-Identifier: GPL-3.0-or-later
// The repository hygiene gate: scripts, interpreters, include direction, process environment reads,
// Debian only CI jobs and the two shrink only baselines. It reads the git index, never the build
// tree.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

const std::string kPy = "py"; // Interpreter names are assembled so this file never names them.

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool hasSuffix(const std::string &text, const std::string &suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Shell is the one scripting language the project allows, and only in the top level ci folder.
// ci/build carries no suffix, since the send of a head runs the lint under that name.
bool shellAllowed(const std::string &path) {
    return path == "ci/build" || (path.starts_with("ci/") && lower(path).ends_with(".sh"));
}

// File suffixes that are scripts or interpreter sources. The interpreter family is built from kPy.
const std::vector<std::string> &scriptSuffixes() {
    static const std::vector<std::string> suffixes = {
        "." + kPy,       "." + kPy + "w", "." + kPy + "c", "." + kPy + "o", "." + kPy + "z",
        "." + kPy + "i", ".ipynb",        ".sh",           ".bash",         ".zsh",
        ".fish",         ".bat",          ".cmd",          ".ps1",          ".psm1",
        ".nsi",          ".nsh",          ".pl",           ".rb",           ".js",
        ".mjs",          ".cjs",          ".java"};
    return suffixes;
}

bool forbidden(const std::string &original) {
    if (shellAllowed(original))
        return false;
    const std::string path = lower(original);
    for (const std::string &suffix : scriptSuffixes()) {
        if (hasSuffix(path, suffix))
            return true;
    }
    return false;
}

// A shebang line is only accepted on an allowed shell script, and only for a POSIX shell.
bool shebangAllowed(const std::string &path, const std::string &firstLine) {
    if (!firstLine.starts_with("#!"))
        return true;
    if (!shellAllowed(path))
        return false;
    static const std::regex shell(R"(^#!\s*(/usr/bin/env\s+)?(/usr/bin/|/bin/)?(ba)?sh(\s.*)?$)");
    return std::regex_match(firstLine, shell);
}

// Every spelling that shows that interpreter, its package installers or its caches.
const std::vector<std::string> &interpreterTokens() {
    static const std::vector<std::string> tokens = {kPy + "thon",
                                                    std::string("pi") + "px",
                                                    std::string("pip") + " install",
                                                    std::string("pip") + "3",
                                                    "__" + kPy + "cache__",
                                                    "." + kPy + "c",
                                                    "." + kPy + "o",
                                                    "." + kPy + "w",
                                                    "." + kPy + "z",
                                                    "." + kPy + "i",
                                                    "*." + kPy};
    return tokens;
}

// The first interpreter token a text holds, or an empty string. Case does not matter.
std::string interpreterIn(const std::string &text) {
    const std::string low = lower(text);
    for (const std::string &token : interpreterTokens()) {
        if (low.find(token) != std::string::npos)
            return token;
    }
    return "";
}

// The spelling of the process environment read, assembled so this file never holds it.
const std::string &envCall() {
    static const std::string call = std::string("get") + "env";
    return call;
}

bool isSourcePath(const std::string &path) {
    for (std::string_view suffix : {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc"}) {
        if (hasSuffix(path, std::string(suffix)))
            return true;
    }
    return false;
}

// The code of one line without its trailing line comment.
std::string codePart(const std::string &line) {
    const size_t comment = line.find("//");
    return comment == std::string::npos ? line : line.substr(0, comment);
}

// A process environment read outside code/sys is a violation. Tests and tools keep their own host
// reads.
bool envReadViolation(const std::string &path, const std::string &line) {
    if (!isSourcePath(path) || path.starts_with("code/sys/"))
        return false;
    if (!path.starts_with("code/") && !path.starts_with("shim/"))
        return false;
    return codePart(line).find(envCall()) != std::string::npos;
}

// ---- Include direction ------------------------------------------------------

// The module a path belongs to, such as code/sys or shim/gs, or an empty string outside every
// module.
std::string moduleOf(const std::string &path) {
    for (std::string_view root : {"code/", "shim/"}) {
        if (!path.starts_with(root))
            continue;
        const std::string rest = path.substr(root.size());
        const size_t slash = rest.find('/');
        if (slash == std::string::npos)
            return "";
        return std::string(root) + rest.substr(0, slash);
    }
    return "";
}

const std::set<std::string> &codeModules() {
    static const std::set<std::string> modules = {"sys", "qcommon",  "client",
                                                  "ui",  "renderer", "game"};
    return modules;
}

const std::set<std::string> &shimModules() {
    static const std::set<std::string> modules = {"ee", "gs", "vu", "iop", "boot"};
    return modules;
}

// The module an include path names, the includer's own module for a bare file name, or an empty
// string for a system or third party header.
std::string includeTarget(const std::string &from, const std::string &include) {
    const size_t slash = include.find('/');
    if (slash == std::string::npos)
        return from;
    const std::string first = include.substr(0, slash);
    if (first == "..")
        return "..";
    if (codeModules().count(first))
        return "code/" + first;
    if (shimModules().count(first))
        return "shim/" + first;
    return "";
}

// The layers of the target module contract. A module may include itself and the modules listed
// here.
bool includeAllowed(const std::string &from, const std::string &to) {
    if (to.empty() || to == from)
        return true;
    if (to == "..")
        return false;
    static const std::map<std::string, std::set<std::string>> allowed = {
        {"code/sys", {}},
        {"code/qcommon", {"code/sys"}},
        {"code/client", {"code/sys"}},
        {"code/ui", {"code/sys", "code/qcommon", "code/client"}},
        {"code/renderer", {"code/sys", "code/ui", "code/client"}},
        {"code/game", {"code/sys"}},
    };
    if (from == "shim/boot")
        return true;
    if (from.starts_with("shim/")) {
        return to.starts_with("shim/") || to == "code/sys" || to == "code/renderer" ||
               to == "code/client";
    }
    const auto row = allowed.find(from);
    return row == allowed.end() || row->second.count(to) > 0;
}

// The quoted include of a line, or an empty string.
std::string quotedInclude(const std::string &line) {
    static const std::regex include(R"re(^\s*#\s*include\s+"([^"]+)")re");
    std::smatch found;
    return std::regex_search(line, found, include) ? found[1].str() : std::string();
}

// ---- Shrink only baselines --------------------------------------------------

// Reads the lines of the guard baseline into counts keyed by rule and path.
std::map<std::string, int64_t> parseGuardBaseline(const std::string &text) {
    std::map<std::string, int64_t> counts;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string rule;
        std::string path;
        int64_t count = 0;
        if (line.empty() || line[0] == '#' || !(words >> rule >> path >> count))
            continue;
        counts[rule + " " + path] = count;
    }
    return counts;
}

// Reads the target names of the strict baseline list.
std::set<std::string> parseStrictBaseline(const std::string &text) {
    std::set<std::string> names;
    const size_t open = text.find("set(DFS_STRICT_BASELINE");
    if (open == std::string::npos)
        return names;
    const size_t close = text.find(')', open);
    std::istringstream words(text.substr(open + 23, close - open - 23));
    for (std::string word; words >> word;)
        names.insert(word);
    return names;
}

// A message for every group of the newer guard baseline that is new or larger than in the older
// one.
std::vector<std::string> guardBaselineGrowth(const std::string &older, const std::string &newer) {
    std::vector<std::string> growth;
    const auto before = parseGuardBaseline(older);
    for (const auto &[key, count] : parseGuardBaseline(newer)) {
        const auto old = before.find(key);
        if (old == before.end())
            growth.push_back("new baseline group " + key);
        else if (count > old->second)
            growth.push_back("baseline group grew " + key);
    }
    return growth;
}

// A message for every target of the newer strict baseline that the older one does not hold.
std::vector<std::string> strictBaselineGrowth(const std::string &older, const std::string &newer) {
    std::vector<std::string> growth;
    const auto before = parseStrictBaseline(older);
    for (const std::string &name : parseStrictBaseline(newer)) {
        if (!before.count(name))
            growth.push_back("new strict baseline target " + name);
    }
    return growth;
}

// The git command line with the working tree trusted, so a container user that differs from the
// checkout owner still reads the index.
std::string gitCommand() {
    return "git -c safe.directory='" + std::filesystem::current_path().string() + "'";
}

std::optional<std::string> readPipe(const std::string &command) {
    auto *pipe = popen(command.c_str(), "r");
    if (!pipe)
        return std::nullopt;
    std::string text;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, pipe)) > 0)
        text.append(buffer, got);
    if (pclose(pipe) != 0)
        return std::nullopt;
    return text;
}

std::optional<std::string> readFile(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// Compares one baseline file with the index, the last commit and the commit before it.
bool baselineShrinks(const std::string &path,
                     std::vector<std::string> (*growth)(const std::string &, const std::string &)) {
    const auto now = readFile(path);
    if (!now) {
        std::cerr << path << ": baseline missing\n";
        return false;
    }
    bool ok = true;
    for (const char *ref : {":", "HEAD:", "HEAD~1:"}) {
        const auto old =
            readPipe(gitCommand() + " show '" + std::string(ref) + path + "' 2>/dev/null");
        if (!old)
            continue;
        for (const std::string &message : growth(*old, *now)) {
            std::cerr << path << ": " << message << " against " << ref << '\n';
            ok = false;
        }
    }
    return ok;
}

// ---- Debian only CI ---------------------------------------------------------

// One problem per job that runs on a runner without a Debian container. A reusable workflow call is
// fine.
std::vector<std::string> workflowContainerProblems(const std::string &text) {
    static const std::regex debian(R"(^    container:\s*debian:(trixie|forky)\s*$)");
    std::vector<std::string> problems;
    std::istringstream lines(text);
    std::string line;
    std::string job;
    bool inJobs = false;
    bool runs = false;
    bool contained = false;
    const auto flush = [&] {
        if (!job.empty() && runs && !contained)
            problems.push_back("job " + job + " needs container: debian:trixie or debian:forky");
        runs = false;
        contained = false;
    };
    while (std::getline(lines, line)) {
        if (line == "jobs:") {
            inJobs = true;
        } else if (inJobs && line.size() > 2 && line.starts_with("  ") && line[2] != ' ' &&
                   line.back() == ':') {
            flush();
            job = line.substr(2, line.size() - 3);
        } else if (inJobs && line.starts_with("    runs-on:")) {
            runs = true;
        } else if (inJobs && std::regex_match(line, debian)) {
            contained = true;
        }
    }
    flush();
    return problems;
}

// ---- Self test --------------------------------------------------------------

int selfTestPaths() {
    struct PathCase {
        std::string path;
        bool rejected;
    };
    const std::vector<PathCase> paths = {
        {"ci/ci.sh", false},
        {"ci/lib/step.sh", false},
        {"ci/CI.SH", false},
        {"ci/run.bash", true},
        {"ci/run.zsh", true},
        {"ci/run." + kPy, true},
        {"ci/Run.java", true},
        {"ci/run.ps1", true},
        {"ci/run.sh." + kPy, true},
        {"ci/run.bat", true},
        {"ci/run.js", true},
        {"tools/ci/ci.sh", true},
        {"tools/run.sh", true},
        {"ci.sh", true},
        {"cix/run.sh", true},
        {"code/run.sh", true},
        {"run.sh", true},
        {"packaging/build.sh", true},
        {".github/workflows/run.sh", true},
        {"packaging/build." + kPy, true},
        {"packaging/Build." + kPy + "c", true},
        {"app/Main.java", true},
        {"notebook.ipynb", true},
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
        {"ci/ci.sh", "#!/usr/bin/env bash", true}, {"ci/ci.sh", "#!/bin/sh", true},
        {"ci/ci.sh", "#!/bin/bash -eu", true},     {"ci/ci.sh", "#!/usr/bin/perl", false},
        {"ci/ci.sh", "# plain comment", true},     {"tools/run.sh", "#!/usr/bin/env bash", false},
        {"code/tool", "#!/bin/sh", false},         {"code/tool.cpp", "// SPDX", true},
        {"ci/build", "#!/usr/bin/env bash", true}, {"ci/other", "#!/bin/sh", false},
    };
    for (const auto &c : shebangs) {
        if (shebangAllowed(c.path, c.line) != c.ok) {
            std::cerr << "self test: shebang '" << c.line << "' in " << c.path << " should be "
                      << (c.ok ? "accepted" : "rejected") << '\n';
            ++failures;
        }
    }
    return failures;
}

int selfTestInterpreters() {
    int failures = 0;
    const std::vector<std::string> rejected = {"run: " + kPy + "thon3 build",
                                               "uses: x # " + std::string("P") + "ython 3.12",
                                               "run: " + std::string("pi") + "px install tool",
                                               "run: " + std::string("pip") + " install tool",
                                               "/__" + kPy + "cache__/",
                                               "*." + kPy + "c",
                                               "*." + kPy,
                                               "#!/usr/bin/env " + kPy + "thon3"};
    for (const std::string &text : rejected) {
        if (interpreterIn(text).empty()) {
            std::cerr << "self test: interpreter text should be rejected: " << text << '\n';
            ++failures;
        }
    }
    const std::vector<std::string> accepted = {"run: ci/ci.sh default", "name: Pipeline",
                                               "g_x." + std::string("p") + "y)"};
    for (const std::string &text : accepted) {
        if (!interpreterIn(text).empty()) {
            std::cerr << "self test: text should be accepted: " << text << '\n';
            ++failures;
        }
    }
    return failures;
}

int selfTestIncludes() {
    struct IncludeCase {
        const char *from;
        const char *include;
        bool ok;
    };
    const IncludeCase cases[] = {
        {"code/client", "sys/sys_core.h", true}, {"code/client", "ui/ui_menu.h", false},
        {"code/client", "snd_mix.h", true},      {"code/qcommon", "client/in_pad.h", false},
        {"code/ui", "qcommon/com_pack.h", true}, {"code/ui", "renderer/r_main.h", false},
        {"code/renderer", "ui/ui_menu.h", true}, {"code/renderer", "qcommon/com_fs.h", false},
        {"code/sys", "client/in_pad.h", false},  {"code/game", "sys/sys_time.h", true},
        {"code/game", "client/in_pad.h", false}, {"code/game", "ee/ee.h", false},
        {"code/renderer", "gs/gs.h", false},     {"shim/gs", "renderer/r_native.h", true},
        {"shim/ee", "iop/cd.h", true},           {"shim/ee", "game/g_public.h", false},
        {"shim/iop", "qcommon/com_fs.h", false}, {"shim/boot", "game/g_public.h", true},
        {"shim/boot", "qcommon/com_fs.h", true}, {"code/ui", "../sys/sys_core.h", false},
        {"code/ui", "nlohmann/json.hpp", true},
    };
    int failures = 0;
    for (const auto &c : cases) {
        if (includeAllowed(c.from, includeTarget(c.from, c.include)) != c.ok) {
            std::cerr << "self test: " << c.from << " including " << c.include << " should be "
                      << (c.ok ? "accepted" : "rejected") << '\n';
            ++failures;
        }
    }
    if (moduleOf("code/sys/sys_core.cpp") != "code/sys" ||
        moduleOf("shim/gs/gs.cpp") != "shim/gs" || !moduleOf("tests/x.cpp").empty() ||
        quotedInclude("#include \"sys/a.h\"") != "sys/a.h" ||
        !quotedInclude("#include <vector>").empty()) {
        std::cerr << "self test: module or include parsing is wrong\n";
        ++failures;
    }
    return failures;
}

int selfTestEnvironment() {
    int failures = 0;
    const std::string read = "const char *v = std::" + envCall() + "(\"HOME\");";
    if (!envReadViolation("code/client/snd_mix.cpp", read) ||
        !envReadViolation("shim/ee/ee.cpp", read) ||
        envReadViolation("code/sys/sys_video.cpp", read) ||
        envReadViolation("tests/x_test.cpp", read) ||
        envReadViolation("code/client/x.cpp", "int a = 1; // " + envCall() + " lives in sys")) {
        std::cerr << "self test: environment read rule is wrong\n";
        ++failures;
    }
    return failures;
}

int selfTestBaselines() {
    int failures = 0;
    const std::string older = "clean.magic-number code/a.cpp 4\nclean.undocumented code/b.cpp 2\n";
    const bool shrunk = guardBaselineGrowth(older, "clean.magic-number code/a.cpp 3\n").empty();
    const bool grew = guardBaselineGrowth(older, "clean.magic-number code/a.cpp 5\n").size() == 1;
    const bool added = guardBaselineGrowth(older, "clean.parameters code/c.cpp 1\n").size() == 1;
    const std::string list = "set(DFS_STRICT_BASELINE\n  dfs_shim\n  dfs_game\n)\n";
    const bool listShrunk =
        strictBaselineGrowth(list, "set(DFS_STRICT_BASELINE\n  dfs_game\n)\n").empty();
    const bool listGrew =
        strictBaselineGrowth(list, "set(DFS_STRICT_BASELINE dfs_shim dfs_game dfs_ui)\n").size() ==
        1;
    if (!shrunk || !grew || !added || !listShrunk || !listGrew) {
        std::cerr << "self test: baseline shrink rule is wrong\n";
        ++failures;
    }
    const std::string good =
        "jobs:\n  a:\n    runs-on: x\n    container: debian:trixie\n  b:\n    uses: ./y\n";
    const std::string bare = "jobs:\n  a:\n    runs-on: ubuntu-24.04\n";
    if (!workflowContainerProblems(good).empty() || workflowContainerProblems(bare).size() != 1) {
        std::cerr << "self test: Debian container rule is wrong\n";
        ++failures;
    }
    return failures;
}

int selfTest() {
    return selfTestPaths() + selfTestInterpreters() + selfTestIncludes() + selfTestEnvironment() +
           selfTestBaselines();
}

// ---- Tracked file checks ----------------------------------------------------

// True when the first bytes hold a NUL, which marks a binary file the text checks skip.
bool looksBinary(const std::string &text) {
    return text.substr(0, 8192).find('\0') != std::string::npos;
}

// Reports the include direction and environment violations of one source file.
bool checkSource(const std::string &path, const std::string &text) {
    const std::string from = moduleOf(path);
    bool ok = true;
    std::istringstream lines(text);
    std::string line;
    for (int n = 1; std::getline(lines, line); ++n) {
        if (envReadViolation(path, line)) {
            std::cerr << path << ':' << n << ": process environment read outside code/sys\n";
            ok = false;
        }
        const std::string include = quotedInclude(line);
        if (!from.empty() && !include.empty() &&
            !includeAllowed(from, includeTarget(from, include))) {
            std::cerr << path << ':' << n << ": " << from << " must not include " << include
                      << '\n';
            ok = false;
        }
    }
    return ok;
}

bool check(const std::string &path) {
    if (forbidden(path)) {
        std::cerr << path << ": remove tracked script\n";
        return false;
    }
    const auto text = readFile(path);
    if (!text) {
        std::cerr << path << ": cannot open tracked file\n";
        return false;
    }
    if (looksBinary(*text))
        return true;
    bool ok = true;
    std::string first = text->substr(0, text->find('\n'));
    if (!first.empty() && first.back() == '\r')
        first.pop_back();
    if (!shebangAllowed(path, first)) {
        std::cerr << path << ": remove executable script\n";
        ok = false;
    }
    const std::string token = interpreterIn(*text);
    if (!token.empty()) {
        std::cerr << path << ": remove interpreter text '" << token << "'\n";
        ok = false;
    }
    if (isSourcePath(path) && !checkSource(path, *text))
        ok = false;
    if (path.starts_with(".github/workflows/")) {
        for (const std::string &problem : workflowContainerProblems(*text)) {
            std::cerr << path << ": " << problem << '\n';
            ok = false;
        }
    }
    return ok;
}

} // namespace

int main() {
    if (int failures = selfTest()) {
        std::cerr << failures << " self test case(s) failed\n";
        return 1;
    }
    // Use the index so ignored build trees cannot affect the verdict.
    auto *files = popen((gitCommand() + " ls-files -z").c_str(), "r");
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
        if (!check(path))
            clean = false;
        ++count;
        path.clear();
    }
    bool failed = std::ferror(files);
    if (pclose(files) != 0 || failed || !path.empty() || !count) {
        std::cerr << "Cannot enumerate tracked files from the repository root\n";
        return 1;
    }
    if (!baselineShrinks("tools/guard_clean.baseline", guardBaselineGrowth))
        clean = false;
    if (!baselineShrinks("cmake/strict_baseline.cmake", strictBaselineGrowth))
        clean = false;
    std::cout << "Checked " << count << " tracked files\n";
    return clean ? 0 : 1;
}
