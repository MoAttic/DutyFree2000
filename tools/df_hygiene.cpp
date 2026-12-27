// SPDX-License-Identifier: GPL-3.0-or-later
// The repository hygiene gate over the git index of the current folder, never the build tree.
#include "df_hygiene.h"
#include <cerrno>
#include <cstdio>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>

namespace {

/** The bytes read from a command at a time. */
constexpr size_t kPipeReadBytes = 4096;

/** The status of a child that could not start git, as a shell reports it. */
constexpr int kExecFailedStatus = 127;

/** Turns this child process into git, with its output in the pipe. It never returns. */
[[noreturn]] void becomeGit(int out, bool quiet, char *const *argv) {
    const int sink = quiet ? open("/dev/null", O_WRONLY) : STDERR_FILENO;
    const bool wired = dup2(out, STDOUT_FILENO) >= 0 && dup2(sink, STDERR_FILENO) >= 0;
    if (wired) {
        execvp("git", argv);
    }
    _exit(kExecFailedStatus);
}

/** Everything a descriptor gives until it ends, or nothing when a read fails. */
std::optional<std::string> drain(int from) {
    std::string text;
    char buffer[kPipeReadBytes];
    ssize_t got = 0;
    bool more = true;
    while (more) {
        got = read(from, buffer, sizeof buffer);
        if (got > 0) {
            text.append(buffer, static_cast<size_t>(got));
        }
        const bool interrupted = got < 0 && errno == EINTR;
        more = got > 0 || interrupted;
    }
    if (got < 0) {
        return std::nullopt;
    }
    return text;
}

/** What git printed, or nothing when it did not succeed. The working tree is trusted, so a
 *  container user that differs from the checkout owner still reads the index. No shell runs. */
std::optional<std::string> readGit(std::vector<std::string> args, bool quiet) {
    args.insert(args.begin(),
                {"git", "-c", "safe.directory=" + std::filesystem::current_path().string()});
    std::vector<char *> argv;
    for (std::string &arg : args) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) {
        return std::nullopt;
    }
    const pid_t child = fork();
    if (child == 0) {
        becomeGit(ends[1], quiet, argv.data());
    }
    close(ends[1]);
    if (child < 0) {
        close(ends[0]);
        return std::nullopt;
    }
    auto text = drain(ends[0]);
    close(ends[0]);
    int status = 0;
    const bool waited = waitpid(child, &status, 0) == child;
    const bool succeeded = waited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!succeeded) {
        return std::nullopt;
    }
    return text;
}

/** The repository on disk. The index decides what is tracked, so ignored build trees cannot
 *  affect the verdict. */
class GitRepository final : public dfs::hygiene::Repository {
  public:
    std::optional<std::vector<std::string>> tracked() const override {
        const auto listing = readGit({"ls-files", "-z"}, false);
        if (!listing) {
            return std::nullopt;
        }
        if (!listing->empty() && listing->back() != '\0') {
            return std::nullopt;
        }
        std::vector<std::string> paths;
        std::istringstream names(*listing);
        for (std::string name; std::getline(names, name, '\0');) {
            paths.push_back(name);
        }
        return paths;
    }
    std::optional<std::string> read(const std::string &path) const override {
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return std::nullopt;
        }
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }
    std::optional<std::string> at(const std::string &ref, const std::string &path) const override {
        return readGit({"show", ref + path}, true);
    }
};

} // namespace

/** Runs the gate over the repository of the current folder. */
int main() {
    try {
        return dfs::hygiene::run(GitRepository(), std::cout, std::cerr);
    } catch (const std::exception &error) {
        (void)std::fprintf(stderr, "df_hygiene: %s\n", error.what());
    } catch (...) {
        (void)std::fprintf(stderr, "df_hygiene: an unknown error\n");
    }
    return 1;
}
