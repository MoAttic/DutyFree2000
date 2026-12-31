// SPDX-License-Identifier: GPL-3.0-or-later
// The hygiene rules against a repository held in memory. No git, process or disk.
#include "../tools/df_hygiene.h"
#include "dfs_check.h"
#include <map>
#include <sstream>

using namespace dfs::hygiene;

namespace {

/** A repository of named texts, with older copies under a ref. */
class FakeRepository final : public Repository {
  public:
    std::map<std::string, std::string> files{
        {"tools/guard_clean.baseline", "clean.magic-number code/a.cpp 4\n"},
        {"cmake/strict_baseline.cmake", "set(DFS_STRICT_BASELINE\n  dfs_shim\n)\n"}};
    std::map<std::string, std::string> older;
    std::vector<std::string> unreadable;
    bool listable = true;

    std::optional<std::vector<std::string>> tracked() const override {
        if (!listable)
            return std::nullopt;
        std::vector<std::string> paths = unreadable;
        for (const auto &[path, text] : files)
            paths.push_back(path);
        return paths;
    }
    std::optional<std::string> read(const std::string &path) const override {
        return find(files, path);
    }
    std::optional<std::string> at(const std::string &ref, const std::string &path) const override {
        return find(older, ref + path);
    }

  private:
    static std::optional<std::string> find(const std::map<std::string, std::string> &texts,
                                           const std::string &key) {
        const auto found = texts.find(key);
        return found == texts.end() ? std::nullopt : std::optional(found->second);
    }
};

/** What one run of the gate returned and said. */
struct Verdict {
    int status;
    std::string out, err;
};

Verdict judge(const Repository &repository) {
    std::ostringstream out, err;
    const int status = run(repository, out, err);
    return {status, out.str(), err.str()};
}

/** The verdict of a clean repository that also tracks one more file. */
Verdict judge_with(const std::string &path, const std::string &text) {
    FakeRepository repository;
    repository.files[path] = text;
    return judge(repository);
}

void allows_shell_only_in_the_ci_folder() {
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
    for (const auto &c : paths)
        CHECK(forbidden(c.path) == c.rejected);
}

void accepts_only_a_posix_shebang_on_an_allowed_script() {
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
        {"ci/build", "#!/usr/bin/env bash", true}, {"ci/lint", "#!/bin/sh", true},
        {"ci/other", "#!/bin/sh", false},
    };
    for (const auto &c : shebangs)
        CHECK(shebangAllowed(c.path, c.line) == c.ok);
}

void finds_interpreter_text() {
    const std::vector<std::string> rejected = {"run: " + kPy + "thon3 build",
                                               "uses: x # " + std::string("P") + "ython 3.12",
                                               "run: " + std::string("pi") + "px install tool",
                                               "run: " + std::string("pip") + " install tool",
                                               "/__" + kPy + "cache__/",
                                               "*." + kPy + "c",
                                               "*." + kPy,
                                               "#!/usr/bin/env " + kPy + "thon3"};
    for (const std::string &text : rejected)
        CHECK(!interpreterIn(text).empty());
    const std::vector<std::string> accepted = {"run: ci/ci.sh default", "name: Pipeline",
                                               "g_x." + std::string("p") + "y)"};
    for (const std::string &text : accepted)
        CHECK(interpreterIn(text).empty());
}

void holds_the_include_direction() {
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
    for (const auto &c : cases)
        CHECK(includeAllowed(c.from, includeTarget(c.from, c.include)) == c.ok);
    CHECK(moduleOf("code/sys/sys_core.cpp") == "code/sys");
    CHECK(moduleOf("shim/gs/gs.cpp") == "shim/gs" && moduleOf("tests/x.cpp").empty());
    CHECK(quotedInclude("#include \"sys/a.h\"") == "sys/a.h");
    CHECK(quotedInclude("#include <vector>").empty());
}

void holds_environment_reads_to_sys() {
    const std::string read = "const char *v = std::" + envCall() + "(\"HOME\");";
    CHECK(envReadViolation("code/client/snd_mix.cpp", read));
    CHECK(envReadViolation("shim/ee/ee.cpp", read));
    CHECK(!envReadViolation("code/sys/sys_video.cpp", read));
    CHECK(!envReadViolation("tests/x_test.cpp", read));
    CHECK(!envReadViolation("code/client/x.cpp", "int a = 1; // " + envCall() + " lives in sys"));
}

void lets_baselines_only_shrink() {
    const std::string older = "clean.magic-number code/a.cpp 4\nclean.undocumented code/b.cpp 2\n";
    CHECK(guardBaselineGrowth(older, "clean.magic-number code/a.cpp 3\n").empty());
    CHECK(guardBaselineGrowth(older, "clean.magic-number code/a.cpp 5\n").size() == 1);
    CHECK(guardBaselineGrowth(older, "clean.parameters code/c.cpp 1\n").size() == 1);
    const std::string list = "set(DFS_STRICT_BASELINE\n  dfs_shim\n  dfs_game\n)\n";
    CHECK(strictBaselineGrowth(list, "set(DFS_STRICT_BASELINE\n  dfs_game\n)\n").empty());
    CHECK(
        strictBaselineGrowth(list, "set(DFS_STRICT_BASELINE dfs_shim dfs_game dfs_ui)\n").size() ==
        1);
}

void needs_a_debian_container_for_a_running_job() {
    const std::string good =
        "jobs:\n  a:\n    runs-on: x\n    container: debian:trixie\n  b:\n    uses: ./y\n";
    const std::string bare = "jobs:\n  a:\n    runs-on: ubuntu-24.04\n";
    CHECK(workflowContainerProblems(good).empty());
    CHECK(workflowContainerProblems(bare).size() == 1);
}

void passes_a_clean_repository() {
    const Verdict verdict = judge(FakeRepository());
    CHECK(verdict.status == 0 && verdict.err.empty());
    CHECK(verdict.out == "Checked 2 tracked files\n");
}

void fails_when_nothing_can_be_listed() {
    FakeRepository unlisted;
    unlisted.listable = false;
    CHECK(judge(unlisted).status == 1);
    FakeRepository empty;
    empty.files.clear();
    CHECK(judge(empty).status == 1);
}

void names_each_violation_of_a_tracked_file() {
    const std::string script = judge_with("tools/run.sh", "echo\n").err;
    CHECK(script == "tools/run.sh: remove tracked script\n");
    CHECK(judge_with("code/tool", "#!/bin/sh\n").err == "code/tool: remove executable script\n");
    CHECK(judge_with("docs/a.md", "run " + kPy + "thon\n").err ==
          "docs/a.md: remove interpreter text '" + kPy + "thon'\n");
    CHECK(judge_with("code/sys/a.cpp", "#include \"ui/b.h\"\n").err ==
          "code/sys/a.cpp:1: code/sys must not include ui/b.h\n");
    CHECK(judge_with("shim/ee/a.cpp", "\n" + envCall() + "(\"X\");\n").err ==
          "shim/ee/a.cpp:2: process environment read outside code/sys\n");
    const Verdict job = judge_with(".github/workflows/a.yml", "jobs:\n  a:\n    runs-on: x\n");
    CHECK(job.status == 1 && job.err.find("job a needs container") != std::string::npos);
}

void refuses_fonts_and_windows_resources() {
    CHECK(judge_with("assets/a.TTF", "x").err == "assets/a.TTF: remove tracked font\n");
    CHECK(judge_with("assets/a.otf", "x").err == "assets/a.otf: remove tracked font\n");
    for (const char *path : {"packaging/windows/a.rc", "packaging/windows/a.manifest"})
        CHECK(judge_with(path, "x").err == std::string(path) + ": remove Windows resource file\n");
    CHECK(judge_with("docs/a.manifest", "x").status == 0);
}

void skips_the_text_of_a_binary_file() {
    CHECK(judge_with("assets/a.bin", std::string("\0", 1) + kPy + "thon").status == 0);
}

void fails_on_a_tracked_file_it_cannot_read() {
    FakeRepository repository;
    repository.unreadable = {"gone.cpp"};
    CHECK(judge(repository).err == "gone.cpp: cannot open tracked file\n");
}

void compares_each_baseline_with_the_index_and_two_commits() {
    for (const std::string ref : {":", "HEAD:", "HEAD~1:"}) {
        FakeRepository repository;
        repository.older[ref + "tools/guard_clean.baseline"] = "clean.magic-number code/a.cpp 3\n";
        const Verdict verdict = judge(repository);
        CHECK(verdict.status == 1);
        CHECK(verdict.err.ends_with("baseline group grew clean.magic-number code/a.cpp against " +
                                    ref + "\n"));
    }
    FakeRepository strict;
    strict.older[":cmake/strict_baseline.cmake"] = "set(DFS_STRICT_BASELINE\n)\n";
    CHECK(judge(strict).status == 1);
}

void fails_without_a_baseline() {
    FakeRepository repository;
    repository.files.erase("tools/guard_clean.baseline");
    CHECK(judge(repository).err == "tools/guard_clean.baseline: baseline missing\n");
}

} // namespace

int main() {
    test_begin();
    allows_shell_only_in_the_ci_folder();
    accepts_only_a_posix_shebang_on_an_allowed_script();
    finds_interpreter_text();
    holds_the_include_direction();
    holds_environment_reads_to_sys();
    lets_baselines_only_shrink();
    needs_a_debian_container_for_a_running_job();
    passes_a_clean_repository();
    fails_when_nothing_can_be_listed();
    names_each_violation_of_a_tracked_file();
    refuses_fonts_and_windows_resources();
    skips_the_text_of_a_binary_file();
    fails_on_a_tracked_file_it_cannot_read();
    compares_each_baseline_with_the_index_and_two_commits();
    fails_without_a_baseline();
    return test_finish();
}
