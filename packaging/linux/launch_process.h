// SPDX-License-Identifier: GPL-3.0-or-later
// The one seam between the launcher and its process. launch_process.cpp is the real one. The unit
// test links its own definitions.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace df::process {

/** The value of an environment variable, or null when it is unset. */
const char *env(const char *name);
/** Sets an environment variable. False when it cannot. */
bool set_env(const char *name, const std::string &value);
/** True when this user may run the file. */
bool executable(const std::filesystem::path &path);
/** The file of the running program, or empty when it cannot be read. */
std::filesystem::path self_path();
/** Replaces this process by the program of the first argument. Returns only when that fails. */
void exec(std::vector<std::string> args);

} // namespace df::process
