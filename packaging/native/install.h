// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "host.h"
#include <filesystem>
#include <functional>
#include <string>

namespace installer {
namespace fs = std::filesystem;
using Progress = std::function<void(int, const std::string &)>;

std::string extract(const fs::path &source, const fs::path &stage, const Progress &progress,
                    const std::string &expected);
std::string install(const fs::path &source, const fs::path &root, bool replace_existing = false,
                    const Progress &progress = {}, const std::string &expected = {});
std::string validate_disc(const fs::path &path);
void install_runtime(const fs::path &stage, const fs::path &destination);
void write_runtime(const fs::path &binary, const char *first, const char *last);
void write_bundled_files(const fs::path &root);

inline std::unique_ptr<std::ostream> output(const fs::path &path) {
    return df::host::create(path);
}

} // namespace installer
