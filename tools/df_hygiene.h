// SPDX-License-Identifier: GPL-3.0-or-later
// The rules of the repository hygiene gate: scripts, interpreters, include direction, process
// environment reads, Debian only CI jobs and the two shrink only baselines. df_hygiene.cpp reads
// the git index for them and the unit test reads a repository in memory.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <ostream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace dfs::hygiene {

/** The module roots and the two modules most rules name. */
inline constexpr const char *kCodeRoot = "code/";
inline constexpr const char *kShimRoot = "shim/";
inline constexpr const char *kSys = "code/sys";
inline constexpr const char *kClient = "code/client";
/** The call that opens the strict baseline list. */
inline constexpr std::string_view kStrictOpen = "set(DFS_STRICT_BASELINE";
/** The leading bytes of a file that are searched for a NUL. */
inline constexpr size_t kBinaryProbeBytes = 8192;
/** The spaces before a job name in a workflow. */
inline constexpr size_t kJobIndentBytes = 2;

// Interpreter names are assembled so this file never names them.
inline const std::string kPy = "py";

/** Returns the text with its letters in lower case. */
inline std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

/** True when the text ends with the suffix. */
inline bool hasSuffix(const std::string &text, const std::string &suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/** Shell is the one scripting language the project allows, and only in the top level ci folder.
 *  ci/build and ci/lint carry no suffix, since the runner starts them by those names. */
inline bool shellAllowed(const std::string &path) {
    const bool script = path.starts_with("ci/") && lower(path).ends_with(".sh");
    return path == "ci/build" || path == "ci/lint" || script;
}

/** File suffixes that are scripts or interpreter sources. The interpreter family is built from
 *  kPy. */
inline const std::vector<std::string> &scriptSuffixes() {
    static const std::vector<std::string> suffixes = {
        "." + kPy,       "." + kPy + "w", "." + kPy + "c", "." + kPy + "o", "." + kPy + "z",
        "." + kPy + "i", ".ipynb",        ".sh",           ".bash",         ".zsh",
        ".fish",         ".bat",          ".cmd",          ".ps1",          ".psm1",
        ".nsi",          ".nsh",          ".pl",           ".rb",           ".js",
        ".mjs",          ".cjs",          ".java"};
    return suffixes;
}

/** True when a tracked path is a script outside the allowed shell scripts. */
inline bool forbidden(const std::string &original) {
    if (shellAllowed(original))
        return false;
    const std::string path = lower(original);
    for (const std::string &suffix : scriptSuffixes()) {
        if (hasSuffix(path, suffix))
            return true;
    }
    return false;
}

/** Why a tracked file of this name may not be in the repository, or an empty string. Fonts are
 *  downloaded by nobody and shipped by nobody, and Shimmy writes the Windows resources. */
inline std::string refusedFile(const std::string &original) {
    const std::string path = lower(original);
    if (hasSuffix(path, ".ttf") || hasSuffix(path, ".otf"))
        return "remove tracked font";
    const bool resource = hasSuffix(path, ".rc") || hasSuffix(path, ".manifest");
    if (resource && path.starts_with("packaging/windows/"))
        return "remove Windows resource file";
    return "";
}

/** A shebang line is only accepted on an allowed shell script, and only for a POSIX shell. */
inline bool shebangAllowed(const std::string &path, const std::string &firstLine) {
    if (!firstLine.starts_with("#!"))
        return true;
    if (!shellAllowed(path))
        return false;
    static const std::regex shell(R"(^#!\s*(/usr/bin/env\s+)?(/usr/bin/|/bin/)?(ba)?sh(\s.*)?$)");
    return std::regex_match(firstLine, shell);
}

/** Every spelling that shows that interpreter, its package installers or its caches. */
inline const std::vector<std::string> &interpreterTokens() {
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

/** The first interpreter token a text holds, or an empty string. Case does not matter. */
inline std::string interpreterIn(const std::string &text) {
    const std::string low = lower(text);
    for (const std::string &token : interpreterTokens()) {
        if (low.find(token) != std::string::npos)
            return token;
    }
    return "";
}

/** The spelling of the process environment read, assembled so this file never holds it. */
inline const std::string &envCall() {
    static const std::string call = std::string("get") + "env";
    return call;
}

/** True when the path names a C or C++ source or header. */
inline bool isSourcePath(const std::string &path) {
    for (std::string_view suffix : {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc"}) {
        if (hasSuffix(path, std::string(suffix)))
            return true;
    }
    return false;
}

/** The code of one line without its trailing line comment. */
inline std::string codePart(const std::string &line) {
    const size_t comment = line.find("//");
    return comment == std::string::npos ? line : line.substr(0, comment);
}

/** A process environment read outside code/sys is a violation. Tests and tools keep their own
 *  host reads. */
inline bool envReadViolation(const std::string &path, const std::string &line) {
    if (!isSourcePath(path) || path.starts_with("code/sys/"))
        return false;
    if (!path.starts_with(kCodeRoot) && !path.starts_with(kShimRoot))
        return false;
    return codePart(line).find(envCall()) != std::string::npos;
}

// ---- Include direction ------------------------------------------------------

/** The module a path belongs to, such as code/sys or shim/gs, or an empty string outside every
 *  module. */
inline std::string moduleOf(const std::string &path) {
    for (std::string_view root : {kCodeRoot, kShimRoot}) {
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

/** The module folders under code. */
inline const std::set<std::string> &codeModules() {
    static const std::set<std::string> modules = {"sys", "qcommon",  "client",
                                                  "ui",  "renderer", "game"};
    return modules;
}

/** The module folders under shim. */
inline const std::set<std::string> &shimModules() {
    static const std::set<std::string> modules = {"ee", "gs", "vu", "iop", "boot"};
    return modules;
}

/** The module an include path names, the includer's own module for a bare file name, or an empty
 *  string for a system or third party header. */
inline std::string includeTarget(const std::string &from, const std::string &include) {
    const size_t slash = include.find('/');
    if (slash == std::string::npos)
        return from;
    const std::string first = include.substr(0, slash);
    if (first == "..")
        return "..";
    if (codeModules().count(first))
        return kCodeRoot + first;
    if (shimModules().count(first))
        return kShimRoot + first;
    return "";
}

/** The layers of the target module contract. A module may include itself and the modules listed
 *  here. */
inline bool includeAllowed(const std::string &from, const std::string &to) {
    if (to.empty() || to == from)
        return true;
    if (to == "..")
        return false;
    static const std::map<std::string, std::set<std::string>> allowed = {
        {kSys, {}},
        {"code/qcommon", {kSys}},
        {kClient, {kSys}},
        {"code/ui", {kSys, "code/qcommon", kClient}},
        {"code/renderer", {kSys, "code/ui", kClient}},
        {"code/game", {kSys}},
    };
    if (from == "shim/boot")
        return true;
    if (from.starts_with(kShimRoot)) {
        const bool base = to.starts_with(kShimRoot) || to == kSys;
        const bool host = to == "code/renderer" || to == kClient;
        return base || host;
    }
    const auto row = allowed.find(from);
    return row == allowed.end() || row->second.count(to) > 0;
}

/** The quoted include of a line, or an empty string. */
inline std::string quotedInclude(const std::string &line) {
    static const std::regex include(R"re(^\s*#\s*include\s+"([^"]+)")re");
    std::smatch found;
    return std::regex_search(line, found, include) ? found[1].str() : std::string();
}

// ---- Shrink only baselines --------------------------------------------------

/** Reads the lines of the guard baseline into counts keyed by rule and path. */
inline std::map<std::string, int64_t> parseGuardBaseline(const std::string &text) {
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

/** Reads the target names of the strict baseline list. */
inline std::set<std::string> parseStrictBaseline(const std::string &text) {
    std::set<std::string> names;
    const size_t open = text.find(kStrictOpen);
    if (open == std::string::npos)
        return names;
    const size_t close = text.find(')', open);
    std::istringstream words(
        text.substr(open + kStrictOpen.size(), close - open - kStrictOpen.size()));
    for (std::string word; words >> word;)
        names.insert(word);
    return names;
}

/** A message for every group of the newer guard baseline that is new or larger than in the older
 *  one. */
inline std::vector<std::string> guardBaselineGrowth(const std::string &older,
                                                    const std::string &newer) {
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

/** A message for every target of the newer strict baseline that the older one does not hold. */
inline std::vector<std::string> strictBaselineGrowth(const std::string &older,
                                                     const std::string &newer) {
    std::vector<std::string> growth;
    const auto before = parseStrictBaseline(older);
    for (const std::string &name : parseStrictBaseline(newer)) {
        if (!before.count(name))
            growth.push_back("new strict baseline target " + name);
    }
    return growth;
}

/** The tracked files of a repository, read the way the gate needs them. */
class Repository {
  public:
    Repository() = default;
    Repository(const Repository &) = delete;
    Repository &operator=(const Repository &) = delete;
    virtual ~Repository() = default;
    // Every tracked path, or nothing when they cannot be listed.
    virtual std::optional<std::vector<std::string>> tracked() const = 0;
    // The working tree content of a path.
    virtual std::optional<std::string> read(const std::string &path) const = 0;
    // The content of a path in the index (":") or in a commit ("HEAD:"), if it is there.
    virtual std::optional<std::string> at(const std::string &ref,
                                          const std::string &path) const = 0;
};

/** Compares one baseline file with the index, the last commit and the commit before it. */
inline bool baselineShrinks(const Repository &repository, const std::string &path,
                            std::vector<std::string> (*growth)(const std::string &,
                                                               const std::string &),
                            std::ostream &err) {
    const auto now = repository.read(path);
    if (!now) {
        err << path << ": baseline missing\n";
        return false;
    }
    bool ok = true;
    for (const char *ref : {":", "HEAD:", "HEAD~1:"}) {
        const auto old = repository.at(ref, path);
        if (!old)
            continue;
        for (const std::string &message : growth(*old, *now)) {
            err << path << ": " << message << " against " << ref << '\n';
            ok = false;
        }
    }
    return ok;
}

// ---- Debian only CI ---------------------------------------------------------

/** True for the line that names a job: two spaces, the name and a colon. */
inline bool isJobLine(const std::string &line) {
    if (line.size() <= kJobIndentBytes || line.back() != ':')
        return false;
    return line.starts_with("  ") && line[kJobIndentBytes] != ' ';
}

/** One problem per job that runs on a runner without a Debian container. A reusable workflow call
 *  is fine. */
inline std::vector<std::string> workflowContainerProblems(const std::string &text) {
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
        } else if (inJobs && isJobLine(line)) {
            flush();
            job = line.substr(kJobIndentBytes, line.size() - kJobIndentBytes - 1);
        } else if (inJobs && line.starts_with("    runs-on:")) {
            runs = true;
        } else if (inJobs && std::regex_match(line, debian)) {
            contained = true;
        }
    }
    flush();
    return problems;
}

// ---- Tracked file checks ----------------------------------------------------

/** True when the first bytes hold a NUL, which marks a binary file the text checks skip. */
inline bool looksBinary(const std::string &text) {
    return text.substr(0, kBinaryProbeBytes).find('\0') != std::string::npos;
}

/** Reports the include direction and environment violations of one source file. */
inline bool checkSource(const std::string &path, const std::string &text, std::ostream &err) {
    const std::string from = moduleOf(path);
    bool ok = true;
    std::istringstream lines(text);
    std::string line;
    for (int n = 1; std::getline(lines, line); ++n) {
        if (envReadViolation(path, line)) {
            err << path << ':' << n << ": process environment read outside code/sys\n";
            ok = false;
        }
        const std::string include = quotedInclude(line);
        if (!from.empty() && !include.empty() &&
            !includeAllowed(from, includeTarget(from, include))) {
            err << path << ':' << n << ": " << from << " must not include " << include << '\n';
            ok = false;
        }
    }
    return ok;
}

/** Runs every text check on one tracked file, and returns false on a violation. */
inline bool check(const Repository &repository, const std::string &path, std::ostream &err) {
    if (forbidden(path)) {
        err << path << ": remove tracked script\n";
        return false;
    }
    if (const std::string reason = refusedFile(path); !reason.empty()) {
        err << path << ": " << reason << '\n';
        return false;
    }
    const auto text = repository.read(path);
    if (!text) {
        err << path << ": cannot open tracked file\n";
        return false;
    }
    if (looksBinary(*text))
        return true;
    bool ok = true;
    std::string first = text->substr(0, text->find('\n'));
    if (!first.empty() && first.back() == '\r')
        first.pop_back();
    if (!shebangAllowed(path, first)) {
        err << path << ": remove executable script\n";
        ok = false;
    }
    const std::string token = interpreterIn(*text);
    if (!token.empty()) {
        err << path << ": remove interpreter text '" << token << "'\n";
        ok = false;
    }
    if (isSourcePath(path) && !checkSource(path, *text, err))
        ok = false;
    if (path.starts_with(".github/workflows/")) {
        for (const std::string &problem : workflowContainerProblems(*text)) {
            err << path << ": " << problem << '\n';
            ok = false;
        }
    }
    return ok;
}

/** Runs every check over a repository and returns the exit status of the gate. */
inline int run(const Repository &repository, std::ostream &out, std::ostream &err) {
    const auto paths = repository.tracked();
    if (!paths || paths->empty()) {
        err << "Cannot enumerate tracked files from the repository root\n";
        return 1;
    }
    bool clean = true;
    for (const std::string &path : *paths) {
        if (!check(repository, path, err))
            clean = false;
    }
    if (!baselineShrinks(repository, "tools/guard_clean.baseline", guardBaselineGrowth, err))
        clean = false;
    if (!baselineShrinks(repository, "cmake/strict_baseline.cmake", strictBaselineGrowth, err))
        clean = false;
    out << "Checked " << paths->size() << " tracked files\n";
    return clean ? 0 : 1;
}
} // namespace dfs::hygiene
