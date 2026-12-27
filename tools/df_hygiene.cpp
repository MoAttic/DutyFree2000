// SPDX-License-Identifier: GPL-3.0-or-later
// The repository hygiene gate over the git index of the current folder, never the build tree.
#include "df_hygiene.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {

/** The bytes read from a command at a time. */
constexpr size_t kPipeReadBytes = 4096;

/** The git command line with the working tree trusted, so a container user that differs from the
 *  checkout owner still reads the index. */
std::string gitCommand() {
    return "git -c safe.directory='" + std::filesystem::current_path().string() + "'";
}

/** What a command printed, or nothing when it did not succeed. */
std::optional<std::string> readPipe(const std::string &command) {
    auto *pipe = popen(command.c_str(), "r");
    if (!pipe)
        return std::nullopt;
    std::string text;
    char buffer[kPipeReadBytes];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, pipe)) > 0)
        text.append(buffer, got);
    const bool failed = std::ferror(pipe) != 0;
    if (pclose(pipe) != 0 || failed)
        return std::nullopt;
    return text;
}

/** The repository on disk. The index decides what is tracked, so ignored build trees cannot
 *  affect the verdict. */
class GitRepository final : public dfs::hygiene::Repository {
  public:
    std::optional<std::vector<std::string>> tracked() const override {
        const auto listing = readPipe(gitCommand() + " ls-files -z");
        if (!listing)
            return std::nullopt;
        if (!listing->empty() && listing->back() != '\0')
            return std::nullopt;
        std::vector<std::string> paths;
        std::istringstream names(*listing);
        for (std::string name; std::getline(names, name, '\0');)
            paths.push_back(name);
        return paths;
    }
    std::optional<std::string> read(const std::string &path) const override {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return std::nullopt;
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }
    std::optional<std::string> at(const std::string &ref, const std::string &path) const override {
        return readPipe(gitCommand() + " show '" + ref + path + "' 2>/dev/null");
    }
};

} // namespace

/** Runs the gate over the repository of the current folder. */
int main() {
    return dfs::hygiene::run(GitRepository(), std::cout, std::cerr);
}
