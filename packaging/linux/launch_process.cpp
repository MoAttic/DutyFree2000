// SPDX-License-Identifier: GPL-3.0-or-later
#include "launch_process.h"
#include <cstdlib>
#include <system_error>
#include <unistd.h>

namespace df::process {

const char *env(const char *name) {
    return std::getenv(name);
}

bool set_env(const char *name, const std::string &value) {
    return setenv(name, value.c_str(), 1) == 0;
}

bool executable(const std::filesystem::path &path) {
    return access(path.c_str(), X_OK) == 0;
}

std::filesystem::path self_path() {
    std::error_code error;
    auto self = std::filesystem::canonical("/proc/self/exe", error);
    return error ? std::filesystem::path{} : self;
}

void exec(std::vector<std::string> args) {
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (std::string &arg : args) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    execv(argv.front(), argv.data());
}

} // namespace df::process
