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
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

/** The bytes read from a command at a time. */
constexpr size_t kPipeReadBytes = 4096;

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
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    if (quiet) {
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }
    pid_t child = 0;
    const int spawned = posix_spawnp(&child, "git", &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (spawned != 0) {
        close(ends[0]);
        return std::nullopt;
    }
    std::string text;
    char buffer[kPipeReadBytes];
    ssize_t got = 0;
    do {
        got = read(ends[0], buffer, sizeof buffer);
        if (got > 0) {
            text.append(buffer, static_cast<size_t>(got));
        }
    } while (got > 0 || (got < 0 && errno == EINTR));
    close(ends[0]);
    int status = 0;
    const bool waited = waitpid(child, &status, 0) == child;
    if (got < 0 || !waited || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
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
